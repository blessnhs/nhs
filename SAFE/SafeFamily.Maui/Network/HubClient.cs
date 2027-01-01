using System.Net.Sockets;
using System.Security.Authentication;
using Google.Protobuf;

namespace SafeFamily.Network;

public enum HubState
{
    Stopped,
    Connecting,
    Ready,
}

/// <summary>
/// HUB 연결. 끊기면 간격을 늘려 가며 다시 접속하고 로그인까지 마친다.
/// 이벤트는 백그라운드 스레드에서 호출된다.
/// </summary>
public sealed class HubClient(string host, int port, IReadOnlyCollection<string> pins, Func<string> machineId, Func<string> machineName)
{
    private static readonly TimeSpan ReplyTimeout = TimeSpan.FromSeconds(10);
    private static readonly TimeSpan LoginTimeout = TimeSpan.FromSeconds(30);

    private readonly SemaphoreSlim _requestLock = new(1, 1);
    private readonly object _lock = new();
    private CancellationTokenSource? _running;
    private TaskCompletionSource _wake = NewSignal();
    private PacketStream? _stream;
    private (int Id, TaskCompletionSource<byte[]> Reply)? _waiting;

    public HubState State { get; private set; } = HubState.Stopped;
    public event Action<HubState>? StateChanged;

    /// <summary>로그인에 성공해 새 세션을 받음. 저장해 두면 다음부터 구글 로그인이 필요 없다.</summary>
    public event Action<Session>? SignedIn;

    /// <summary>더 이상 이 로그인으로 접속할 수 없음. 인자는 사용자에게 보여 줄 이유</summary>
    public event Action<string>? SignedOut;

    /// <summary>서버의 TLS 공개키가 앱이 아는 것과 다름. 접속하지 않고 계속 다시 시도한다.</summary>
    public event Action? ServerNotTrusted;

    /// <summary>서버가 먼저 보낸 패킷 (번호, 본문)</summary>
    public event Action<int, byte[]>? Pushed;

    /// <summary>저장된 세션 또는 구글 ID 토큰 중 하나로 접속을 시작한다.</summary>
    public void Start(Session? session, string? googleIdToken)
    {
        Stop();
        var running = new CancellationTokenSource();
        lock (_lock)
            _running = running;
        _ = Task.Run(() => RunAsync(session, googleIdToken, running.Token));
    }

    public void Stop()
    {
        lock (_lock)
        {
            _running?.Cancel();
            _running = null;
        }
        SetState(HubState.Stopped);
    }

    /// <summary>앱이 다시 화면에 나왔을 때, 다음 재접속을 기다리지 않고 바로 시도한다.</summary>
    public void Wake()
    {
        lock (_lock)
            _wake.TrySetResult();
    }

    /// <summary>요청을 보내고 정해진 번호의 응답을 기다린다. 응답이 없으면 연결을 끊어, 늦은 응답이 다음 요청과 섞이지 않게 한다.</summary>
    public async Task<T> RequestAsync<T>(int requestId, IMessage request, int replyId, MessageParser<T> parser)
        where T : IMessage<T>
    {
        await _requestLock.WaitAsync();
        try
        {
            var reply = new TaskCompletionSource<byte[]>(TaskCreationOptions.RunContinuationsAsynchronously);
            PacketStream stream;
            lock (_lock)
            {
                if (State != HubState.Ready || _stream == null)
                    throw new IOException("Not connected.");
                stream = _stream;
                _waiting = (replyId, reply);
            }

            try
            {
                using var timeout = new CancellationTokenSource(ReplyTimeout);
                await stream.WriteAsync(requestId, request, timeout.Token);
                return parser.ParseFrom(await reply.Task.WaitAsync(timeout.Token));
            }
            catch (Exception ex)
            {
                stream.Dispose();
                throw new IOException("Request failed.", ex);
            }
            finally
            {
                lock (_lock)
                    _waiting = null;
            }
        }
        finally
        {
            _requestLock.Release();
        }
    }

    private async Task RunAsync(Session? session, string? googleIdToken, CancellationToken token)
    {
        int failures = 0;
        while (!token.IsCancellationRequested)
        {
            SetState(HubState.Connecting, token);
            try
            {
                using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
                timeout.CancelAfter(LoginTimeout);
                using var stream = await PacketStream.ConnectAsync(host, port, pins, timeout.Token);

                var (result, newSession) = await LoginAsync(stream, session, googleIdToken, timeout.Token);
                if (result == LoginResult.Refused)
                {
                    End("로그인이 만료됐습니다. 다시 로그인해 주세요.", token);
                    return;
                }
                if (result == LoginResult.Ok)
                {
                    timeout.CancelAfter(Timeout.InfiniteTimeSpan);
                    failures = 0;
                    session = newSession;
                    googleIdToken = null;
                    if (!token.IsCancellationRequested)
                        SignedIn?.Invoke(newSession!);
                    await ReceiveUntilKickedAsync(stream, token);
                    End("다른 곳에서 로그인해 연결이 끊겼습니다.", token);
                    return;
                }
            }
            catch (AuthenticationException)
            {
                System.Diagnostics.Trace.TraceWarning("HUB TLS certificate was rejected.");
                if (!token.IsCancellationRequested)
                    ServerNotTrusted?.Invoke();
            }
            catch (Exception ex) when (ex is IOException or SocketException or OperationCanceledException or
                ObjectDisposedException or InvalidDataException or InvalidProtocolBufferException)
            {
                System.Diagnostics.Trace.TraceWarning("HUB connection ended: {0}", ex.GetType().Name);
            }

            if (token.IsCancellationRequested)
                return;
            SetState(HubState.Connecting, token);
            await DelayAsync(TimeSpan.FromSeconds(1 << Math.Min(failures++, 4)), token);
        }
    }

    private enum LoginResult { Ok, Retry, Refused }

    private async Task<(LoginResult, Session?)> LoginAsync(PacketStream stream, Session? session, string? googleIdToken, CancellationToken token)
    {
        await stream.WriteAsync((int)PROTOCOL.IdPktVersionReq, new VERSION_REQ(), token);
        await ReadReplyAsync(stream, (int)PROTOCOL.IdPktVersionRes, token);

        await stream.WriteAsync((int)CHANNEL_PROTOCOL.IdPktChannelEnterReq,
            new CHANNEL_ENTER_REQ { VarChannelId = (int)CHANNEL_ID.ChannelSafe }, token);

        if (googleIdToken != null)
        {
            await stream.WriteAsync((int)PROTOCOL.IdPktLoginReq, new LOGIN_REQ
            {
                VarUid = "",  // 필수 필드지만 HUB 는 토큰에서 확인한 계정만 쓴다
                VarToken = googleIdToken,
                VarMachineId = machineId(),
                VarCamName = machineName(),
                VarIp = "",
            }, token);
            var res = LOGIN_RES.Parser.ParseFrom(await ReadReplyAsync(stream, (int)PROTOCOL.IdPktLoginRes, token));
            return res.VarCode switch
            {
                ErrorCode.Success => (LoginResult.Ok, new Session(res.VarIndex, res.VarToken, res.VarEmail, res.VarName)),
                ErrorCode.LoginFailed => (LoginResult.Refused, null),
                _ => (LoginResult.Retry, null),
            };
        }

        if (session == null)
            return (LoginResult.Refused, null);

        await stream.WriteAsync((int)PROTOCOL.IdPktReconnectReq, new RECONNECT_REQ
        {
            VarIndex = session.Index,
            VarToken = session.Token,
            VarEmail = session.Email,
            VarName = session.Name,
            VarMachineId = machineId(),
            VarMachineName = machineName(),
        }, token);
        var reconnect = RECONNECT_RES.Parser.ParseFrom(await ReadReplyAsync(stream, (int)PROTOCOL.IdPktReconnectRes, token));
        return reconnect.VarCode switch
        {
            ErrorCode.Success => (LoginResult.Ok, session),
            ErrorCode.DataBaseError or ErrorCode.SystemError => (LoginResult.Retry, null),
            _ => (LoginResult.Refused, null),
        };
    }

    private static async Task<byte[]> ReadReplyAsync(PacketStream stream, int replyId, CancellationToken token)
    {
        while (true)
        {
            var (id, body) = await stream.ReadAsync(token);
            if (id == replyId)
                return body;
        }
    }

    // 서버가 강제로 로그아웃시키면 돌아오고, 연결이 끊기면 예외가 난다.
    private async Task ReceiveUntilKickedAsync(PacketStream stream, CancellationToken token)
    {
        lock (_lock)
            _stream = stream;
        try
        {
            SetState(HubState.Ready, token);
            while (true)
            {
                var (id, body) = await stream.ReadAsync(token);
                if (id == (int)PROTOCOL.IdPktClientKick)
                    return;

                TaskCompletionSource<byte[]>? reply = null;
                lock (_lock)
                {
                    if (_waiting is { } waiting && waiting.Id == id)
                        reply = waiting.Reply;
                }
                if (reply != null)
                    reply.TrySetResult(body);
                else
                    Pushed?.Invoke(id, body);
            }
        }
        finally
        {
            lock (_lock)
            {
                if (_stream == stream)
                {
                    _stream = null;
                    _waiting?.Reply.TrySetException(new IOException("Disconnected."));
                }
            }
        }
    }

    private void End(string reason, CancellationToken token)
    {
        if (token.IsCancellationRequested)
            return;
        SetState(HubState.Stopped, token);
        SignedOut?.Invoke(reason);
    }

    private async Task DelayAsync(TimeSpan delay, CancellationToken token)
    {
        Task wake;
        lock (_lock)
        {
            _wake = NewSignal();
            wake = _wake.Task;
        }
        await Task.WhenAny(Task.Delay(delay, token), wake);
    }

    // token 은 이 상태를 알리는 접속이 아직 유효한지 확인하는 데 쓴다. 로그아웃한 뒤 예전 접속이 상태를 덮어쓰지 않게 한다.
    private void SetState(HubState state, CancellationToken token = default)
    {
        lock (_lock)
        {
            if (token.IsCancellationRequested || State == state)
                return;
            State = state;
        }
        StateChanged?.Invoke(state);
    }

    private static TaskCompletionSource NewSignal() => new(TaskCreationOptions.RunContinuationsAsynchronously);
}

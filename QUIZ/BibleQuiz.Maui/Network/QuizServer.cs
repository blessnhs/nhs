using System.Net.Sockets;
using Google.Protobuf;

namespace BibleQuiz.Network;

/// <summary>Message 는 사용자에게 그대로 보여 줄 수 있는 이유</summary>
public sealed class QuizServerException(string message, Exception? inner = null) : Exception(message, inner);

/// <summary>
/// 오늘의 퀴즈와 랭킹을 맡는 HUB. 요청이 드물어 연결을 유지하지 않고, 요청마다 접속해 이 기기의 게스트 계정으로 로그인한다.
/// </summary>
public sealed class QuizServer(string host, int port)
{
    private static readonly TimeSpan CallTimeout = TimeSpan.FromSeconds(15);

    private readonly SemaphoreSlim _lock = new(1, 1);

    /// <exception cref="QuizServerException">연결, 로그인, 응답 중 하나라도 실패</exception>
    public async Task<T> CallAsync<T>(int requestId, IMessage request, int replyId, MessageParser<T> parser) where T : IMessage<T>
    {
        // 같은 기기로 다시 로그인하면 HUB 가 앞의 연결을 끊으므로 한 번에 하나씩 보낸다.
        await _lock.WaitAsync();
        try
        {
            using var timeout = new CancellationTokenSource(CallTimeout);
            return await Task.Run(async () =>
            {
                using var stream = await PacketStream.ConnectAsync(host, port, timeout.Token);
                await LoginAsync(stream, timeout.Token);
                await stream.WriteAsync(requestId, request, timeout.Token);
                return parser.ParseFrom(await ReadReplyAsync(stream, replyId, timeout.Token));
            });
        }
        catch (Exception ex) when (ex is IOException or SocketException or OperationCanceledException or InvalidDataException or InvalidProtocolBufferException)
        {
            throw new QuizServerException("서버에 연결하지 못했습니다. 인터넷 연결을 확인하고 다시 시도해 주세요.", ex);
        }
        finally
        {
            _lock.Release();
        }
    }

    private static async Task LoginAsync(PacketStream stream, CancellationToken token)
    {
        await stream.WriteAsync((int)PROTOCOL.IdPktVersionReq, new VERSION_REQ(), token);
        await ReadReplyAsync(stream, (int)PROTOCOL.IdPktVersionRes, token);
        await stream.WriteAsync((int)CHANNEL_PROTOCOL.IdPktChannelEnterReq,
            new CHANNEL_ENTER_REQ { VarChannelId = (int)CHANNEL_ID.ChannelQuiz }, token);
        await stream.WriteAsync((int)PROTOCOL.IdPktLoginReq, new LOGIN_REQ
        {
            VarUid = "",  // 필수 필드지만 HUB 는 토큰으로 확인한 계정만 쓴다
            VarToken = GuestDevice.LoginToken,
            VarMachineId = GuestDevice.MachineId,
            VarCamName = DeviceInfo.Current.Model,
            VarIp = "",
        }, token);
        var login = LOGIN_RES.Parser.ParseFrom(await ReadReplyAsync(stream, (int)PROTOCOL.IdPktLoginRes, token));
        if (login.VarCode != ErrorCode.Success)
            throw new QuizServerException("서버에 로그인하지 못했습니다. 잠시 뒤에 다시 시도해 주세요.");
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
}

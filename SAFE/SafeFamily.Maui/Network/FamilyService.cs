using Google.Protobuf;

namespace SafeFamily.Network;

/// <summary>가족 관련 요청과 현재 가족 상태. 이벤트는 백그라운드 스레드에서 호출된다.</summary>
public sealed class FamilyService
{
    private static readonly TimeSpan RefreshInterval = TimeSpan.FromSeconds(60);

    private readonly HubClient _hub;
    private readonly object _lock = new();
    private int _generation;

    public FamilyService(HubClient hub)
    {
        _hub = hub;
        hub.StateChanged += state =>
        {
            int generation = Interlocked.Increment(ref _generation);
            if (state == HubState.Ready)
                _ = RefreshLoopAsync(generation);
        };
        hub.Pushed += (id, body) =>
        {
            if (id == (int)SAFE_PROTOCOL.IdPktSafeFamilyNty)
                _ = TryRefreshAsync();
            else if (id == (int)SAFE_PROTOCOL.IdPktSafeLocationNty)
                ShowLocation(SAFE_LOCATION_NTY.Parser.ParseFrom(body));
            else if (id == (int)SAFE_PROTOCOL.IdPktSafeAlertNty)
                AlertReceived?.Invoke(SAFE_ALERT_NTY.Parser.ParseFrom(body));
        };
    }

    /// <summary>마지막으로 받은 가족. 아직 받지 못했으면 null</summary>
    public SAFE_FAMILY_RES? Current { get; private set; }
    public event Action? Changed;

    /// <summary>안심 구역, SOS 등 사용자에게 바로 알릴 일</summary>
    public event Action<SAFE_ALERT_NTY>? AlertReceived;

    public void Clear()
    {
        lock (_lock)
            Current = null;
        Changed?.Invoke();
    }

    public async Task RefreshAsync()
    {
        var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeFamilyReq, new SAFE_FAMILY_REQ(),
            (int)SAFE_PROTOCOL.IdPktSafeFamilyRes, SAFE_FAMILY_RES.Parser);
        lock (_lock)
        {
            if (res.VarResult != SAFE_RESULT.SafeOk || _hub.State != HubState.Ready || res.Equals(Current))
                return;
            Current = res;
        }
        Changed?.Invoke();
    }

    /// <summary>접속되어 있으면 새로 받는다. 끊긴 줄 모르던 연결도 이때 드러나 다시 접속한다.</summary>
    public void RefreshSoon()
    {
        if (_hub.State == HubState.Ready)
            _ = TryRefreshAsync();
    }

    // 화면이 들고 있는 객체는 고치지 않고 새로 만들어 바꾼다.
    private void ShowLocation(SAFE_LOCATION_NTY nty)
    {
        lock (_lock)
        {
            if (Current == null)
                return;
            var next = Current.Clone();
            if (next.VarMembers.FirstOrDefault(m => m.VarIndex == nty.VarIndex) is not { } member)
                return;
            member.VarLocation = nty.VarLocation;
            Current = next;
        }
        Changed?.Invoke();
    }

    public async Task<SAFE_RESULT> CreateFamilyAsync()
    {
        var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeFamilyCreateReq, new SAFE_FAMILY_CREATE_REQ(),
            (int)SAFE_PROTOCOL.IdPktSafeFamilyCreateRes, SAFE_FAMILY_CREATE_RES.Parser);
        await TryRefreshAsync();
        return res.VarResult;
    }

    public Task<SAFE_INVITE_CREATE_RES> CreateInviteAsync(SAFE_ROLE role) =>
        _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeInviteCreateReq, new SAFE_INVITE_CREATE_REQ { VarRole = role },
            (int)SAFE_PROTOCOL.IdPktSafeInviteCreateRes, SAFE_INVITE_CREATE_RES.Parser);

    public Task<SAFE_INVITE_CHECK_RES> CheckInviteAsync(string code) =>
        _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeInviteCheckReq, new SAFE_INVITE_CHECK_REQ { VarInviteCode = code },
            (int)SAFE_PROTOCOL.IdPktSafeInviteCheckRes, SAFE_INVITE_CHECK_RES.Parser);

    public async Task<SAFE_RESULT> JoinAsync(string code, bool consent)
    {
        var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeJoinReq,
            new SAFE_JOIN_REQ { VarInviteCode = code, VarConsent = consent },
            (int)SAFE_PROTOCOL.IdPktSafeJoinRes, SAFE_JOIN_RES.Parser);
        await TryRefreshAsync();
        return res.VarResult;
    }

    /// <param name="memberIndex">내보낼 자녀의 계정 번호. null 이면 내가 나간다.</param>
    public async Task<SAFE_RESULT> LeaveAsync(long? memberIndex)
    {
        var req = new SAFE_LEAVE_REQ();
        if (memberIndex is { } index)
            req.VarIndex = index;
        var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeLeaveReq, req,
            (int)SAFE_PROTOCOL.IdPktSafeLeaveRes, SAFE_LEAVE_RES.Parser);
        await TryRefreshAsync();
        return res.VarResult;
    }

    public async Task<SAFE_RESULT> AddZoneAsync(SAFE_ZONE zone)
    {
        var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeZoneAddReq, new SAFE_ZONE_ADD_REQ { VarZone = zone },
            (int)SAFE_PROTOCOL.IdPktSafeZoneAddRes, SAFE_ZONE_ADD_RES.Parser);
        await TryRefreshAsync();
        return res.VarResult;
    }

    public async Task<SAFE_RESULT> DeleteZoneAsync(string zoneId)
    {
        var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeZoneDeleteReq, new SAFE_ZONE_DELETE_REQ { VarZoneId = zoneId },
            (int)SAFE_PROTOCOL.IdPktSafeZoneDeleteRes, SAFE_ZONE_DELETE_RES.Parser);
        await TryRefreshAsync();
        return res.VarResult;
    }

    public async Task<SAFE_RESULT> SendSosAsync()
    {
        var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeSosReq, new SAFE_SOS_REQ(),
            (int)SAFE_PROTOCOL.IdPktSafeSosRes, SAFE_SOS_RES.Parser);
        await TryRefreshAsync();
        return res.VarResult;
    }

    /// <param name="childIndex">SOS 를 확인할 자녀의 계정 번호. null 이면 내 SOS 를 취소한다.</param>
    public async Task<SAFE_RESULT> CloseSosAsync(long? childIndex)
    {
        var req = new SAFE_SOS_CLOSE_REQ();
        if (childIndex is { } index)
            req.VarIndex = index;
        var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeSosCloseReq, req,
            (int)SAFE_PROTOCOL.IdPktSafeSosCloseRes, SAFE_SOS_CLOSE_RES.Parser);
        await TryRefreshAsync();
        return res.VarResult;
    }

    public Task RegisterPushTokenAsync(string token) =>
        _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafePushTokenReq, new SAFE_PUSH_TOKEN_REQ { VarToken = token },
            (int)SAFE_PROTOCOL.IdPktSafePushTokenRes, SAFE_PUSH_TOKEN_RES.Parser);

    public static string Describe(SAFE_RESULT result) => result switch
    {
        SAFE_RESULT.SafeOk => "",
        SAFE_RESULT.SafeNotAllowed => "이 작업을 할 권한이 없습니다.",
        SAFE_RESULT.SafeInviteInvalid => "초대 코드가 맞지 않거나 시간이 지났습니다.",
        SAFE_RESULT.SafeAlreadyInFamily => "이미 가족에 참여하고 있습니다.",
        SAFE_RESULT.SafeFamilyFull => "가족 인원이 가득 찼습니다. (최대 10명)",
        SAFE_RESULT.SafeTooManyTries => "코드를 여러 번 틀렸습니다. 10분 뒤에 다시 시도해 주세요.",
        SAFE_RESULT.SafeZoneFull => "안심 구역은 10개까지 만들 수 있습니다.",
        SAFE_RESULT.SafeConsentRequired => "위치 공유에 동의해야 참여할 수 있습니다.",
        _ => "서버 오류가 발생했습니다. 잠시 뒤 다시 시도해 주세요.",
    };

    // 접속되어 있는 동안 60초마다 새로 받는다. HUB 가 응답 없는 접속으로 보고 끊는 것도 막는다.
    private async Task RefreshLoopAsync(int generation)
    {
        while (generation == Volatile.Read(ref _generation))
        {
            await TryRefreshAsync();
            await Task.Delay(Current == null ? TimeSpan.FromSeconds(5) : RefreshInterval);
        }
    }

    private async Task TryRefreshAsync()
    {
        try
        {
            await RefreshAsync();
        }
        catch (IOException)
        {
            // 연결이 끊긴 경우. 다시 접속되면 새로 받는다.
        }
    }
}

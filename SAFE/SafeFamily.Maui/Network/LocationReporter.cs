namespace SafeFamily.Network;

/// <summary>
/// 내 위치를 HUB 로 보낸다. 연결이 끊겨 있으면 가장 새로운 것 하나만 들고 있다가 다시 연결되면 보낸다.
/// </summary>
public sealed class LocationReporter
{
    private readonly HubClient _hub;
    private readonly Func<long> _elapsedMs;
    private readonly object _lock = new();
    private Report? _pending;
    private TaskCompletionSource _sent = new(TaskCreationOptions.RunContinuationsAsynchronously);
    private bool _sending;

    private sealed record Report(SAFE_LOCATION_REPORT_REQ Request, long MeasuredAt);

    /// <param name="elapsedMs">폰이 켜진 뒤 지난 시간(잠든 시간 포함). 시계를 바꿔도 영향을 받지 않는다.</param>
    public LocationReporter(HubClient hub, Func<long> elapsedMs)
    {
        _hub = hub;
        _elapsedMs = elapsedMs;
        hub.StateChanged += state =>
        {
            if (state == HubState.Ready)
                _ = SendAsync();
        };
    }

    /// <summary>서버가 더는 내 위치를 받지 않음 (가족에서 나갔거나 내보내짐)</summary>
    public event Action? Refused;

    /// <param name="sharing">위치 공유를 켜 두었는지. 공유를 끈 채 SOS 를 보낼 때만 false</param>
    /// <returns>이 위치(또는 그 뒤의 더 새로운 위치)를 서버가 받으면 끝나는 작업</returns>
    public Task ReportAsync(double latitude, double longitude, float accuracy, long measuredAtElapsedMs, bool sharing = true) =>
        EnqueueAsync(new Report(new SAFE_LOCATION_REPORT_REQ
        {
            VarState = sharing ? SAFE_LOCATION_STATE.SafeLocationOn : SAFE_LOCATION_STATE.SafeLocationOff,
            VarLatitude = latitude,
            VarLongitude = longitude,
            VarAccuracy = accuracy,
        }, measuredAtElapsedMs));

    /// <summary>위치 공유가 꺼졌다고 알린다. 보호자에게는 마지막 위치와 '꺼짐'이 보인다.</summary>
    public Task ReportOffAsync() =>
        EnqueueAsync(new Report(new SAFE_LOCATION_REPORT_REQ { VarState = SAFE_LOCATION_STATE.SafeLocationOff }, _elapsedMs()));

    public void Clear()
    {
        lock (_lock)
        {
            _pending = null;
            _sent.TrySetResult();
        }
    }

    private Task EnqueueAsync(Report report)
    {
        Task sent;
        lock (_lock)
        {
            _pending = report;
            if (_sent.Task.IsCompleted)
                _sent = new(TaskCreationOptions.RunContinuationsAsynchronously);
            sent = _sent.Task;
        }
        if (_hub.State == HubState.Connecting)
            _hub.Wake();
        _ = SendAsync();
        return sent;
    }

    private async Task SendAsync()
    {
        lock (_lock)
        {
            if (_sending)
                return;
            _sending = true;
        }

        while (true)
        {
            Report? report;
            lock (_lock)
            {
                report = _hub.State == HubState.Ready ? _pending : null;
                if (report == null)
                {
                    _sending = false;
                    return;
                }
            }

            try
            {
                if (report.Request.HasVarLatitude)
                    report.Request.VarAgeMs = Math.Max(0, _elapsedMs() - report.MeasuredAt);
                var res = await _hub.RequestAsync((int)SAFE_PROTOCOL.IdPktSafeLocationReportReq, report.Request,
                    (int)SAFE_PROTOCOL.IdPktSafeLocationReportRes, SAFE_LOCATION_REPORT_RES.Parser);
                if (res.VarResult == SAFE_RESULT.SafeNotAllowed)
                {
                    Clear();
                    Refused?.Invoke();
                    continue;
                }
                if (res.VarResult != SAFE_RESULT.SafeOk)
                    throw new IOException("The server could not save the location.");

                lock (_lock)
                {
                    if (_pending == report)
                    {
                        _pending = null;
                        _sent.TrySetResult();
                    }
                }
            }
            catch (IOException)
            {
                // 들고 있다가 다음 위치가 나오거나 다시 연결될 때 보낸다.
                lock (_lock)
                    _sending = false;
                return;
            }
        }
    }
}

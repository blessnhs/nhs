namespace OMOK.Baduk;

internal sealed class BadukMatchClock
{
    internal const int MainSeconds = 300;
    internal const int PeriodSeconds = 30;
    internal const int PeriodCount = 3;

    private double _mainRemaining = MainSeconds;
    private int _periodsRemaining = PeriodCount;

    internal (int Seconds, int Periods, bool InOvertime) Read(double elapsed)
    {
        if (elapsed < _mainRemaining)
            return ((int)Math.Ceiling(_mainRemaining - elapsed), _periodsRemaining, false);

        double overtime = elapsed - _mainRemaining;
        int used = Math.Min(_periodsRemaining, (int)(overtime / PeriodSeconds));
        int periods = _periodsRemaining - used;
        int seconds = periods > 0 ? (int)Math.Ceiling(PeriodSeconds - overtime % PeriodSeconds) : 0;
        return (seconds, periods, true);
    }

    internal void FinishTurn(double elapsed)
    {
        var reading = Read(elapsed);
        _mainRemaining = Math.Max(0, _mainRemaining - elapsed);
        _periodsRemaining = reading.Periods;
    }
}

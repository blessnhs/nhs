namespace OMOK.Baduk;

internal static class BadukAudio
{
    private const string SoundKey = "BadukSettings.SoundEnabled";
    private const string OneTouchKey = "BadukSettings.OneTouchPlace";
    private const string AiFallbackKey = "MatchSettings.AiFallback";

    internal static bool IsSoundEnabled
    {
        get => Preferences.Default.Get(SoundKey, true);
        set => Preferences.Default.Set(SoundKey, value);
    }

    internal static bool IsOneTouchPlace
    {
        get => Preferences.Default.Get(OneTouchKey, false);
        set => Preferences.Default.Set(OneTouchKey, value);
    }

    internal static bool IsAiMatchFallbackEnabled
    {
        get => Preferences.Default.Get(AiFallbackKey, true);
        set => Preferences.Default.Set(AiFallbackKey, value);
    }

    internal static void PlayStone()
    {
        if (!IsSoundEnabled)
            return;

        TryHaptic(HapticFeedbackType.Click);
        PlayTone(92, 45);
    }

    internal static void PlayCapture()
    {
        if (!IsSoundEnabled)
            return;

        TryHaptic(HapticFeedbackType.LongPress);
        PlayTone(28, 95);
    }

    internal static void PlayCountdown()
    {
        if (!IsSoundEnabled)
            return;

        TryHaptic(HapticFeedbackType.Click);
        PlayTone(24, 110);
    }

    private static void TryHaptic(HapticFeedbackType type)
    {
        try
        {
            if (HapticFeedback.Default.IsSupported)
                HapticFeedback.Default.Perform(type);
        }
        catch
        {
        }
    }

    private static void PlayTone(int toneCode, int durationMs)
    {
#if ANDROID
        try
        {
            using var tg = new Android.Media.ToneGenerator(Android.Media.Stream.Music, 70);
            tg.StartTone((Android.Media.Tone)toneCode, durationMs);
        }
        catch
        {
        }
#endif
    }
}

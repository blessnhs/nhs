using OMOK.Baduk;

namespace OMOK.Views;

internal sealed class BadukPuzzleProgress
{
    internal static int Completed(int difficulty) =>
        Math.Clamp(Preferences.Default.Get(Key(difficulty), 0), 0, BadukPuzzleCatalog.StageCount);

    internal static void Complete(int difficulty, int stage)
    {
        if (stage == Completed(difficulty) + 1 && stage <= BadukPuzzleCatalog.StageCount)
            Preferences.Default.Set(Key(difficulty), stage);
    }

    private static string Key(int difficulty) => $"BadukLifeDeath.v1.{difficulty}";
}

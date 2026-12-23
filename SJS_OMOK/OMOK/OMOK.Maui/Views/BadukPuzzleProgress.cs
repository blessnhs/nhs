using OMOK.Baduk;

namespace OMOK.Views;

internal static class BadukPuzzleProgress
{
    private const string SolvedKey = "BadukShorts.SolvedIds.v1";

    private static HashSet<int> LoadSet()
    {
        string raw = Preferences.Default.Get(SolvedKey, "");
        var set = new HashSet<int>();
        if (string.IsNullOrWhiteSpace(raw))
            return set;

        foreach (var part in raw.Split(',', StringSplitOptions.RemoveEmptyEntries))
        {
            if (int.TryParse(part, out int id))
                set.Add(id);
        }
        return set;
    }

    internal static bool IsSolved(int id) => LoadSet().Contains(id);

    internal static int SolvedCount() => LoadSet().Count;

    internal static void MarkSolved(int id)
    {
        var set = LoadSet();
        if (set.Add(id))
            Preferences.Default.Set(SolvedKey, string.Join(",", set.OrderBy(x => x)));
    }
}

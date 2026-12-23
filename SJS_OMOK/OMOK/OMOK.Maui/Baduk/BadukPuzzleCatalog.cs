using System.Text.Json;

namespace OMOK.Baduk;

internal sealed record PuzzleStone(int X, int Y, eTeam Team);

internal sealed record PuzzleBranch(int X, int Y, int Rx, int Ry, bool Win, IReadOnlyList<PuzzleBranch> Next);

internal sealed record BadukPuzzleEntry(
    int Id,
    string TitleKo,
    string TitleEn,
    string GoalKo,
    string GoalEn,
    IReadOnlyList<PuzzleStone> Stones,
    IReadOnlyList<PuzzleStone> Solution,
    IReadOnlyList<PuzzleBranch> Branches);

internal static class BadukPuzzleCatalog
{
    internal const int ViewSize = 9;
    internal const int OffsetX = BadukEngine.Size - ViewSize; // 10..18 (real right edge at 18)
    internal const int OffsetY = 0;                           // 0..8   (real top edge at 0)

    private static readonly Lazy<IReadOnlyList<BadukPuzzleEntry>> Catalog = new(LoadCatalog);

    internal static int Count => Catalog.Value.Count;

    internal static BadukPuzzleEntry Get(int stage)
    {
        int idx = Math.Clamp(stage - 1, 0, Catalog.Value.Count - 1);
        return Catalog.Value[idx];
    }

    internal static (int X, int Y) ToBoard(int vx, int vy) => (OffsetX + vx, OffsetY + vy);

    internal static BadukEngine CreatePosition(BadukPuzzleEntry puzzle)
    {
        var engine = new BadukEngine();
        foreach (var s in puzzle.Stones)
        {
            var (bx, by) = ToBoard(s.X, s.Y);
            if (bx >= 0 && bx < BadukEngine.Size && by >= 0 && by < BadukEngine.Size)
                engine.Board[by, bx] = s.Team;
        }
        return engine;
    }

    private static IReadOnlyList<BadukPuzzleEntry> LoadCatalog()
    {
        using var stream = typeof(BadukPuzzleCatalog).Assembly.GetManifestResourceStream("OMOK.BadukPuzzles.json")
            ?? throw new InvalidOperationException("Missing Baduk puzzle catalog.");
        using var doc = JsonDocument.Parse(stream);

        var list = new List<BadukPuzzleEntry>();
        foreach (var item in doc.RootElement.EnumerateArray())
        {
            int id = item.GetProperty("id").GetInt32();
            string titleKo = item.GetProperty("titleKo").GetString() ?? "";
            string titleEn = item.GetProperty("titleEn").GetString() ?? "";
            string goalKo = item.GetProperty("goalKo").GetString() ?? "";
            string goalEn = item.GetProperty("goalEn").GetString() ?? "";

            var stones = new List<PuzzleStone>();
            foreach (var s in item.GetProperty("stones").EnumerateArray())
            {
                stones.Add(new PuzzleStone(
                    s[0].GetInt32(),
                    s[1].GetInt32(),
                    s[2].GetString() == "W" ? eTeam.White : eTeam.Black));
            }

            var solution = new List<PuzzleStone>();
            foreach (var s in item.GetProperty("solution").EnumerateArray())
            {
                solution.Add(new PuzzleStone(
                    s[0].GetInt32(),
                    s[1].GetInt32(),
                    s[2].GetString() == "W" ? eTeam.White : eTeam.Black));
            }

            var branches = ParseBranches(item.GetProperty("branches"));
            list.Add(new BadukPuzzleEntry(id, titleKo, titleEn, goalKo, goalEn, stones, solution, branches));
        }
        return list;
    }

    private static IReadOnlyList<PuzzleBranch> ParseBranches(JsonElement arr)
    {
        var list = new List<PuzzleBranch>();
        foreach (var b in arr.EnumerateArray())
        {
            list.Add(new PuzzleBranch(
                b.GetProperty("x").GetInt32(),
                b.GetProperty("y").GetInt32(),
                b.GetProperty("rx").GetInt32(),
                b.GetProperty("ry").GetInt32(),
                b.GetProperty("win").GetBoolean(),
                ParseBranches(b.GetProperty("next"))));
        }
        return list;
    }
}

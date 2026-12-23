using System.Text.Json;

namespace OMOK.Baduk;

internal static class BadukPuzzleCatalog
{
    internal const int StageCount = 100;
    internal const int InteriorSize = 5;
    internal const int Offset = 7;

    private static readonly Lazy<JsonDocument> Catalog = new(() =>
    {
        using var stream = typeof(BadukPuzzleCatalog).Assembly.GetManifestResourceStream("OMOK.BadukPuzzles.json")
            ?? throw new InvalidOperationException("Missing Baduk puzzle catalog.");
        return JsonDocument.Parse(stream);
    });

    internal static JsonElement Get(int difficulty, int stage) => Catalog.Value.RootElement[difficulty][stage - 1];

    internal static string DifficultyName(int difficulty, bool korean) => (difficulty, korean) switch
    {
        (0, true) => "초급",
        (1, true) => "중급",
        (2, true) => "고급",
        (0, false) => "Beginner",
        (1, false) => "Intermediate",
        _ => "Advanced"
    };

    internal static (int X, int Y) Point(int index) => (Offset + index % InteriorSize, Offset + index / InteriorSize);

    internal static BadukEngine CreatePosition(string cells)
    {
        var engine = new BadukEngine();
        int lo = Offset - 1;
        int hi = Offset + InteriorSize;
        for (int i = lo; i <= hi; i++)
        {
            engine.Board[lo, i] = engine.Board[hi, i] = eTeam.Black;
            engine.Board[i, lo] = engine.Board[i, hi] = eTeam.Black;
        }
        for (int i = 0; i < cells.Length; i++)
        {
            var (x, y) = Point(i);
            engine.Board[y, x] = cells[i] switch
            {
                'B' => eTeam.Black,
                'W' => eTeam.White,
                _ => eTeam.None
            };
        }
        return engine;
    }
}

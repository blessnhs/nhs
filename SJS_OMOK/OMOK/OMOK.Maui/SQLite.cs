using SQLite;

namespace OMOK;

public static class SQLite
{
    [Table("ResultLog")]
    public class ResultLog
    {
        [PrimaryKey, AutoIncrement, Column("_id")]
        public int Id { get; set; }

        public DateTime Time { get; set; }
        public string OpponentName { get; set; } = "";
        public string MyName { get; set; } = "";
        public byte Result { get; set; }
        public string? BadukReplay { get; set; }
    }

    private static string GetDbPath() =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "OMOK_ResultLog.db");

    public static bool InsertResultLog(DateTime time, string opponentName, byte result, IReadOnlyList<Baduk.BadukReplayMove>? moves = null)
    {
        try
        {
            var data = new ResultLog
            {
                Time = time,
                MyName = $"{User.myInfo.NickName} {Helper.LevelConverter(User.myInfo.level)}",
                OpponentName = opponentName ?? "",
                Result = result,
                BadukReplay = moves is { Count: > 0 } ? System.Text.Json.JsonSerializer.Serialize(moves) : null
            };

            using var db = new SQLiteConnection(GetDbPath());
            db.CreateTable<ResultLog>();
            db.Insert(data);
            return true;
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceWarning("SQLite InsertResultLog error: {0}", ex.Message);
            return false;
        }
    }

    public static List<ResultLog> ReadResultLog()
    {
        try
        {
            using var db = new SQLiteConnection(GetDbPath());
            db.CreateTable<ResultLog>();
            return db.Query<ResultLog>("select * from ResultLog order by Time desc");
        }
        catch (Exception ex)
        {
            System.Diagnostics.Trace.TraceWarning("SQLite ReadResultLog error: {0}", ex.Message);
            return new List<ResultLog>();
        }
    }
}

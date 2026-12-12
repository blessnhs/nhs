using System.Collections.Generic;
using System.IO;
using System.Diagnostics;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace Antioch;

public sealed class UserCacheData
{
    public int FontSize { get; set; } = 20;
    public string BibleName { get; set; } = "창세기";
    public int Chapter { get; set; } = 1;
    public int Verse { get; set; } = 1;
    public bool EnalbeKJV { get; set; } = true;

    [JsonIgnore]
    public string UserName { get; set; }
}

public sealed class BibleReadPlan
{
    public string BibleName { get; set; }
    public int Count { get; set; }
    public int BeginChapter { get; set; }
    public DateTime StartTime { get; set; }
}

public sealed class Underlining
{
    public string BibleName { get; set; }
    public int Chapter { get; set; }
    public int Verse { get; set; }
    public string Color { get; set; }
}

internal sealed class LocalData
{
    public UserCacheData Preferences { get; set; } = new();
    public BibleReadPlan ReadingPlan { get; set; }
    public List<Underlining> Underlinings { get; set; } = new();
}

[JsonSerializable(typeof(LocalData))]
internal sealed partial class ReadingDataJsonContext : JsonSerializerContext;

internal static class LocalDataStore
{
    private static readonly object Gate = new();
    private static string DataPath => Path.Combine(FileSystem.AppDataDirectory, "antioch-data.json");
    private static string BackupPath => DataPath + ".bak";

    private static LocalData ReadFile(string path, out bool invalid)
    {
        invalid = false;
        try
        {
            using var stream = File.OpenRead(path);
            var data = JsonSerializer.Deserialize(stream, ReadingDataJsonContext.Default.LocalData);
            if (data != null)
            {
                data.Preferences ??= new UserCacheData();
                data.Underlinings ??= new List<Underlining>();
                data.Underlinings.RemoveAll(item => item == null);
                return data;
            }
            invalid = true;
        }
        catch (FileNotFoundException) { }
        catch (DirectoryNotFoundException) { }
        catch (JsonException ex)
        {
            Debug.WriteLine($"Could not parse reading data: {ex.Message}");
            invalid = true;
        }
        return null;
    }

    private static LocalData Read()
    {
        try
        {
            return ReadFile(DataPath, out _) ?? ReadFile(BackupPath, out _) ?? new LocalData();
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Debug.WriteLine($"Could not read reading data: {ex.Message}");
            return new LocalData();
        }
    }

    internal static event Action SaveFailed;

    private static void Update(Action<LocalData> update)
    {
        try
        {
            Save(update);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Debug.WriteLine($"Could not save reading data: {ex.Message}");
            SaveFailed?.Invoke();
        }
    }

    private static void Save(Action<LocalData> update)
    {
        lock (Gate)
        {
            Directory.CreateDirectory(FileSystem.AppDataDirectory);
            var primary = ReadFile(DataPath, out bool invalidPrimary);
            var data = primary ?? ReadFile(BackupPath, out _) ?? new LocalData();
            update(data);

            string pending = DataPath + ".tmp";
            try
            {
                using (var stream = File.Create(pending))
                {
                    JsonSerializer.Serialize(stream, data, ReadingDataJsonContext.Default.LocalData);
                    stream.Flush(flushToDisk: true);
                }

                if (primary != null)
                {
                    string backupPending = BackupPath + ".tmp";
                    File.Copy(DataPath, backupPending, overwrite: true);
                    File.Move(backupPending, BackupPath, overwrite: true);
                }
                else if (invalidPrimary)
                {
                    string archive = DataPath + ".corrupt-" + Guid.NewGuid().ToString("N");
                    File.Copy(DataPath, archive);
                }

                File.Move(pending, DataPath, overwrite: true);
            }
            finally
            {
                DeleteTemporary(pending);
                DeleteTemporary(BackupPath + ".tmp");
            }
        }
    }

    private static void DeleteTemporary(string path)
    {
        try { File.Delete(path); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            Debug.WriteLine($"Could not remove the temporary reading-data file: {ex.Message}");
        }
    }

    public static void LoadCacheData()
    {
        lock (Gate)
            User.CacheData = Read().Preferences;
    }

    public static void Upsert(UserCacheData preferences) =>
        Update(data => data.Preferences = preferences);

    public static BibleReadPlan ReadBibleReadPlan()
    {
        lock (Gate)
            return Read().ReadingPlan;
    }

    public static void InsertBibleReadPlan(DateTime date, string name, int count, int beginChapter) =>
        Update(data => data.ReadingPlan = new BibleReadPlan
        {
            StartTime = date, BibleName = name, Count = count, BeginChapter = beginChapter
        });

    public static List<Underlining> ReadUnderlining()
    {
        lock (Gate)
            return Read().Underlinings;
    }

    public static void InsertUnderlining(string bible, int chapter, int verse, string color) =>
        Update(data =>
        {
            data.Underlinings.RemoveAll(item => Matches(item, bible, chapter, verse));
            data.Underlinings.Add(new Underlining
            {
                BibleName = bible, Chapter = chapter, Verse = verse, Color = color
            });
        });

    public static void DeleteUnderlining(string bible, int chapter, int verse) =>
        Update(data => data.Underlinings.RemoveAll(item => Matches(item, bible, chapter, verse)));

    private static bool Matches(Underlining item, string bible, int chapter, int verse) =>
        item.BibleName == bible && item.Chapter == chapter && item.Verse == verse;
}

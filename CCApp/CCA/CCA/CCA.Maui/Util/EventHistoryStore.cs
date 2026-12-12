using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;
using Microsoft.Maui.Storage;

namespace CCA
{
    public sealed class EventHistoryEntry
    {
        public long TimestampUtcMs { get; set; }
        public string CamName { get; set; } = "";
        public string MachineId { get; set; } = "";
        public int AlertType { get; set; }      // 0=Motion, 1=Sound, 2=BatteryLow
        public int Level { get; set; }
        public string ClipPath { get; set; } = "";
        public string DriveFileId { get; set; } = "";
        public string DriveWebLink { get; set; } = "";

        public string AlertTitle => AlertType switch
        {
            (int)AlertEventType.AlertSound => "소리 감지",
            (int)AlertEventType.AlertBatteryLow => "배터리 부족",
            _ => "움직임 감지"
        };

        public string TimeDisplay => DateTimeOffset.FromUnixTimeMilliseconds(TimestampUtcMs)
            .ToLocalTime().ToString("yyyy-MM-dd HH:mm:ss");

        public bool HasPlayableClip => !string.IsNullOrEmpty(ClipPath) && File.Exists(ClipPath);
        public bool IsUploadedToDrive => !string.IsNullOrEmpty(DriveFileId);
    }

    public static class EventHistoryStore
    {
        private const int MaxEntries = 100;
        private static readonly object Sync = new();
        private static string StorePath => Path.Combine(FileSystem.AppDataDirectory, "event_history.json");

        public static event Action Changed;

        public static void Add(string camName, string machineId, AlertEventType alertType, int level, string clipPath = null, long? timestampUtcMs = null)
        {
            lock (Sync)
            {
                try
                {
                    var list = LoadLocked();
                    long ts = timestampUtcMs ?? DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();
                    if (!string.IsNullOrEmpty(clipPath))
                    {
                        var recent = list.FirstOrDefault(x =>
                            x.AlertType == (int)alertType &&
                            string.Equals(x.MachineId, machineId, StringComparison.Ordinal) &&
                            Math.Abs(ts - x.TimestampUtcMs) < 25_000 &&
                            string.IsNullOrEmpty(x.ClipPath));
                        if (recent != null)
                        {
                            recent.ClipPath = clipPath;
                            SaveLocked(list);
                            Changed?.Invoke();
                            return;
                        }
                    }

                    list.Insert(0, new EventHistoryEntry
                    {
                        TimestampUtcMs = ts,
                        CamName = string.IsNullOrWhiteSpace(camName) ? "카메라" : camName,
                        MachineId = machineId ?? "",
                        AlertType = (int)alertType,
                        Level = level,
                        ClipPath = clipPath ?? "",
                    });

                    while (list.Count > MaxEntries)
                        list.RemoveAt(list.Count - 1);

                    SaveLocked(list);
                }
                catch
                {
                }
            }
            Changed?.Invoke();
        }

        public static List<EventHistoryEntry> GetAll()
        {
            lock (Sync)
                return LoadLocked();
        }

        public static void UpdateDriveInfo(string clipPath, string driveFileId, string driveWebLink)
        {
            if (string.IsNullOrEmpty(clipPath) || string.IsNullOrEmpty(driveFileId))
                return;
            bool updated = false;
            lock (Sync)
            {
                try
                {
                    var list = LoadLocked();
                    foreach (var item in list)
                    {
                        if (string.Equals(item.ClipPath, clipPath, StringComparison.Ordinal))
                        {
                            item.DriveFileId = driveFileId;
                            item.DriveWebLink = driveWebLink ?? "";
                            updated = true;
                        }
                    }
                    if (updated)
                        SaveLocked(list);
                }
                catch
                {
                }
            }
            if (updated)
                Changed?.Invoke();
        }

        public static void Remove(EventHistoryEntry target)
        {
            if (target == null)
                return;
            lock (Sync)
            {
                try
                {
                    if (!string.IsNullOrEmpty(target.ClipPath) && File.Exists(target.ClipPath))
                    {
                        try { File.Delete(target.ClipPath); } catch { }
                    }
                    var list = LoadLocked();
                    list.RemoveAll(x => x.TimestampUtcMs == target.TimestampUtcMs && x.ClipPath == target.ClipPath && x.AlertType == target.AlertType);
                    SaveLocked(list);
                }
                catch
                {
                }
            }
            Changed?.Invoke();
        }

        public static void ClearAll()
        {
            lock (Sync)
            {
                try
                {
                    var list = LoadLocked();
                    foreach (var item in list)
                    {
                        if (!string.IsNullOrEmpty(item.ClipPath) && File.Exists(item.ClipPath))
                        {
                            try { File.Delete(item.ClipPath); } catch { }
                        }
                    }
                    if (File.Exists(StorePath))
                        File.Delete(StorePath);
                }
                catch
                {
                }
            }
            Changed?.Invoke();
        }

        private static List<EventHistoryEntry> LoadLocked()
        {
            try
            {
                if (!File.Exists(StorePath))
                    return new List<EventHistoryEntry>();
                string json = File.ReadAllText(StorePath);
                return JsonSerializer.Deserialize<List<EventHistoryEntry>>(json) ?? new List<EventHistoryEntry>();
            }
            catch
            {
                return new List<EventHistoryEntry>();
            }
        }

        private static void SaveLocked(List<EventHistoryEntry> list)
        {
            string json = JsonSerializer.Serialize(list);
            File.WriteAllText(StorePath, json);
        }
    }
}

using System;
using System.Collections.Generic;
using System.Threading.Tasks;
using Microsoft.Maui.Storage;

namespace CCA
{
    public sealed class DriveClipItem
    {
        public string FileId { get; set; } = "";
        public string Name { get; set; } = "";
        public long SizeBytes { get; set; }
        public long CreatedUtcMs { get; set; }
        public string CamName { get; set; } = "";
        public int AlertType { get; set; }
        public int Level { get; set; }
        public string WebViewLink { get; set; } = "";
        public string LocalCachedPath { get; set; } = "";

        public string AlertTitle => AlertType switch
        {
            (int)AlertEventType.AlertSound => "소리 감지",
            (int)AlertEventType.AlertBatteryLow => "배터리 부족",
            _ => "움직임 감지"
        };

        public string TitleLine => Level > 0
            ? $"{AlertTitle} ({Level}%) · {(string.IsNullOrWhiteSpace(CamName) ? "카메라" : CamName)}"
            : $"{AlertTitle} · {(string.IsNullOrWhiteSpace(CamName) ? Name : CamName)}";

        public string TimeDisplay => CreatedUtcMs > 0
            ? DateTimeOffset.FromUnixTimeMilliseconds(CreatedUtcMs).ToLocalTime().ToString("yyyy-MM-dd HH:mm:ss")
            : Name;

        public string SizeDisplay => SizeBytes >= 1024 * 1024
            ? $"{SizeBytes / (1024.0 * 1024.0):0.0} MB"
            : SizeBytes >= 1024
                ? $"{SizeBytes / 1024.0:0} KB"
                : $"{SizeBytes} B";

        public string SubtitleLine => $"{TimeDisplay} · {SizeDisplay}";
    }

    public sealed class DriveOpResult<T>
    {
        public bool Ok { get; init; }
        public T Value { get; init; }
        public bool NeedsAuthorization { get; init; }
        public string ErrorMessage { get; init; } = "";

        public static DriveOpResult<T> Success(T value) => new() { Ok = true, Value = value };
        public static DriveOpResult<T> AuthRequired(string msg = "Google Drive 권한 연결이 필요합니다.") =>
            new() { Ok = false, NeedsAuthorization = true, ErrorMessage = msg };
        public static DriveOpResult<T> Fail(string msg) =>
            new() { Ok = false, ErrorMessage = msg ?? "Google Drive 요청에 실패했습니다." };
    }

    public interface IGoogleDriveClipService
    {
        bool IsAuthorized { get; }
        string CachedFolderUrl { get; }
        Task<DriveOpResult<bool>> AuthorizeInteractiveAsync();
        Task<DriveOpResult<DriveClipItem>> UploadClipAsync(string localPath, string camName, AlertEventType alertType, int level, long timestampUtcMs, bool interactive);
        Task<DriveOpResult<List<DriveClipItem>>> ListClipsAsync(bool interactive);
        Task<DriveOpResult<string>> DownloadClipAsync(DriveClipItem item, bool saveToPublicDownloads, bool interactive);
        Task<DriveOpResult<bool>> DeleteClipAsync(string fileId, bool interactive);
    }

    public static class GoogleDriveClips
    {
        private const string PrefAutoUpload = "cca_drive_auto_upload_v1";
        private static IGoogleDriveClipService service;

        public static event Action StatusChanged;

        public static void Register(IGoogleDriveClipService impl)
        {
            service = impl;
        }

        public static bool IsSupported => service != null;
        public static bool IsAuthorized => service?.IsAuthorized == true;
        public static string FolderUrl => service?.CachedFolderUrl ?? "https://drive.google.com/drive/my-drive";

        public static bool AutoUploadEnabled
        {
            get => Preferences.Default.Get(PrefAutoUpload, true);
            set
            {
                Preferences.Default.Set(PrefAutoUpload, value);
                StatusChanged?.Invoke();
            }
        }

        public static async Task<DriveOpResult<bool>> AuthorizeInteractiveAsync()
        {
            if (service == null)
                return DriveOpResult<bool>.Fail("이 기기에서는 Google Drive 연동을 지원하지 않습니다.");
            var res = await service.AuthorizeInteractiveAsync();
            StatusChanged?.Invoke();
            return res;
        }

        public static Task<DriveOpResult<DriveClipItem>> UploadClipAsync(
            string localPath, string camName, AlertEventType alertType, int level, long timestampUtcMs, bool interactive)
        {
            if (service == null)
                return Task.FromResult(DriveOpResult<DriveClipItem>.Fail("Google Drive 서비스가 초기화되지 않았습니다."));
            return service.UploadClipAsync(localPath, camName, alertType, level, timestampUtcMs, interactive);
        }

        public static Task<DriveOpResult<List<DriveClipItem>>> ListClipsAsync(bool interactive)
        {
            if (service == null)
                return Task.FromResult(DriveOpResult<List<DriveClipItem>>.Fail("Google Drive 서비스가 초기화되지 않았습니다."));
            return service.ListClipsAsync(interactive);
        }

        public static Task<DriveOpResult<string>> DownloadClipAsync(DriveClipItem item, bool saveToPublicDownloads, bool interactive)
        {
            if (service == null)
                return Task.FromResult(DriveOpResult<string>.Fail("Google Drive 서비스가 초기화되지 않았습니다."));
            return service.DownloadClipAsync(item, saveToPublicDownloads, interactive);
        }

        public static Task<DriveOpResult<bool>> DeleteClipAsync(string fileId, bool interactive)
        {
            if (service == null)
                return Task.FromResult(DriveOpResult<bool>.Fail("Google Drive 서비스가 초기화되지 않았습니다."));
            return service.DeleteClipAsync(fileId, interactive);
        }

        public static async Task UploadLocalClipInBackgroundAsync(
            string localPath, string camName, AlertEventType alertType, int level, long timestampUtcMs)
        {
            if (service == null || !AutoUploadEnabled || string.IsNullOrEmpty(localPath))
                return;

            try
            {
                var res = await service.UploadClipAsync(localPath, camName, alertType, level, timestampUtcMs, interactive: false);
                if (res.Ok && res.Value != null)
                {
                    EventHistoryStore.UpdateDriveInfo(localPath, res.Value.FileId, res.Value.WebViewLink);
                    StatusChanged?.Invoke();
                }
            }
            catch (Exception ex)
            {
                ErrorReporter.Report("DriveUpload", ex, "BackgroundUpload");
            }
        }
    }
}

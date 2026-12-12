using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Net;
using System.Net.Http;
using System.Net.Http.Headers;
using System.Text;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;
using Android.Accounts;
using Android.Content;
using Android.Gms.Auth.Api.Identity;
using Android.Gms.Common.Apis;
using Android.Gms.Tasks;
using Android.OS;
using Android.Provider;
using Android.Util;
using Microsoft.Maui.Storage;
using AndroidApp = Android.App.Application;

namespace CCA.Droid
{
    /// <summary>
    /// Google Play Services Identity AuthorizationClient (drive.file 스코프) + Google Drive REST API v3 클라이언트.
    /// 송신 카메라가 녹화한 MP4 감지 클립을 사용자의 Google Drive 'CCA_Events' 폴더에 자동 업로드하고,
    /// 같은 Google 계정으로 로그인한 시청자 기기에서도 목록 조회·다운로드·재생·Drive 열기·삭제가 가능하다.
    /// </summary>
    internal sealed class GoogleDriveClipService : IGoogleDriveClipService
    {
        private const string Tag = "CCA.Drive";
        private const string DriveFileScope = "https://www.googleapis.com/auth/drive.file";
        private const string FolderName = "CCA_Events";
        private const string FolderMime = "application/vnd.google-apps.folder";
        private const string PrefAuthorized = "cca_drive_authorized_v1";
        private const int MaxDriveClips = 50;

        private static readonly HttpClient Http = new() { Timeout = TimeSpan.FromSeconds(60) };

        private readonly SemaphoreSlim authGate = new(1, 1);
        private string cachedFolderId;
        private string cachedFolderEmail;

        public bool IsAuthorized => Preferences.Default.Get(PrefAuthorized, false);

        public string CachedFolderUrl => !string.IsNullOrEmpty(cachedFolderId)
            ? $"https://drive.google.com/drive/folders/{cachedFolderId}"
            : "https://drive.google.com/drive/my-drive";

        public static string CacheDirectory
        {
            get
            {
                string dir = Path.Combine(EventClipRecorder.ClipsDirectory, "DriveCache");
                Directory.CreateDirectory(dir);
                return dir;
            }
        }

        public async Task<DriveOpResult<bool>> AuthorizeInteractiveAsync()
        {
            var tok = await AcquireAccessTokenAsync(interactive: true);
            if (!tok.Ok)
                return tok.NeedsAuthorization
                    ? DriveOpResult<bool>.AuthRequired(tok.ErrorMessage)
                    : DriveOpResult<bool>.Fail(tok.ErrorMessage);

            // 권한 허용 직후 CCA_Events 폴더도 미리 준비
            await EnsureFolderIdAsync(tok.Value);
            return DriveOpResult<bool>.Success(true);
        }

        public async Task<DriveOpResult<DriveClipItem>> UploadClipAsync(
            string localPath, string camName, AlertEventType alertType, int level, long timestampUtcMs, bool interactive)
        {
            if (string.IsNullOrEmpty(localPath) || !File.Exists(localPath))
                return DriveOpResult<DriveClipItem>.Fail("업로드할 로컬 영상 파일이 없습니다.");

            var tok = await AcquireAccessTokenAsync(interactive);
            if (!tok.Ok)
                return tok.NeedsAuthorization
                    ? DriveOpResult<DriveClipItem>.AuthRequired(tok.ErrorMessage)
                    : DriveOpResult<DriveClipItem>.Fail(tok.ErrorMessage);

            string folderId = await EnsureFolderIdAsync(tok.Value);
            if (string.IsNullOrEmpty(folderId))
                return DriveOpResult<DriveClipItem>.Fail("Google Drive CCA_Events 폴더를 준비하지 못했습니다. Google Cloud Console에서 Google Drive API가 활성화되어 있는지 확인하세요.");

            try
            {
                byte[] videoBytes = await File.ReadAllBytesAsync(localPath);
                string safeCam = SanitizeFileToken(string.IsNullOrWhiteSpace(camName) ? "Camera" : camName);
                string tag = alertType == AlertEventType.AlertSound ? "SOUND" : "MOTION";
                string dt = DateTimeOffset.FromUnixTimeMilliseconds(timestampUtcMs).ToLocalTime().ToString("yyyyMMdd_HHmmss");
                string driveFileName = $"CCA_{dt}_{tag}_{safeCam}_{level}.mp4";

                var metadata = new Dictionary<string, object>
                {
                    ["name"] = driveFileName,
                    ["parents"] = new[] { folderId },
                    ["mimeType"] = "video/mp4",
                    ["description"] = $"CCA {(alertType == AlertEventType.AlertSound ? "소리 감지" : "움직임 감지")} ({level}%) · {camName}",
                    ["appProperties"] = new Dictionary<string, string>
                    {
                        ["cca_cam"] = camName ?? "",
                        ["cca_type"] = ((int)alertType).ToString(),
                        ["cca_level"] = level.ToString(),
                        ["cca_ts"] = timestampUtcMs.ToString(),
                    }
                };
                string metaJson = JsonSerializer.Serialize(metadata);

                string boundary = "cca_drive_" + Guid.NewGuid().ToString("N");
                using var ms = new MemoryStream();
                WriteUtf8(ms, $"--{boundary}\r\nContent-Type: application/json; charset=UTF-8\r\n\r\n{metaJson}\r\n");
                WriteUtf8(ms, $"--{boundary}\r\nContent-Type: video/mp4\r\n\r\n");
                ms.Write(videoBytes, 0, videoBytes.Length);
                WriteUtf8(ms, $"\r\n--{boundary}--\r\n");

                using var req = new HttpRequestMessage(
                    HttpMethod.Post,
                    "https://www.googleapis.com/upload/drive/v3/files?uploadType=multipart&fields=id,name,size,createdTime,webViewLink,appProperties");
                req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", tok.Value);
                var content = new ByteArrayContent(ms.ToArray());
                content.Headers.ContentType = MediaTypeHeaderValue.Parse($"multipart/related; boundary={boundary}");
                req.Content = content;

                using var resp = await Http.SendAsync(req);
                string body = await resp.Content.ReadAsStringAsync();
                if (!resp.IsSuccessStatusCode)
                {
                    Log.Warn(Tag, $"UploadClip HTTP {(int)resp.StatusCode}: {body}");
                    if (resp.StatusCode == HttpStatusCode.Unauthorized)
                        Preferences.Default.Set(PrefAuthorized, false);
                    return DriveOpResult<DriveClipItem>.Fail($"Drive 업로드 실패 (HTTP {(int)resp.StatusCode})");
                }

                using var doc = JsonDocument.Parse(body);
                var item = ParseFileElement(doc.RootElement);
                if (string.IsNullOrEmpty(item.CamName)) item.CamName = camName ?? "";
                if (item.CreatedUtcMs <= 0) item.CreatedUtcMs = timestampUtcMs;
                item.AlertType = (int)alertType;
                item.Level = level;
                item.LocalCachedPath = localPath;

                Log.Info(Tag, $"Uploaded clip to Drive: {item.Name} ({item.FileId})");
                _ = System.Threading.Tasks.Task.Run(() => PruneOldDriveClipsAsync(tok.Value, folderId));
                return DriveOpResult<DriveClipItem>.Success(item);
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"UploadClipAsync exception: {ex.Message}");
                ErrorReporter.Report("DriveUpload", ex, "UploadClipAsync");
                return DriveOpResult<DriveClipItem>.Fail($"Drive 업로드 오류: {ex.Message}");
            }
        }

        public async Task<DriveOpResult<List<DriveClipItem>>> ListClipsAsync(bool interactive)
        {
            var tok = await AcquireAccessTokenAsync(interactive);
            if (!tok.Ok)
                return tok.NeedsAuthorization
                    ? DriveOpResult<List<DriveClipItem>>.AuthRequired(tok.ErrorMessage)
                    : DriveOpResult<List<DriveClipItem>>.Fail(tok.ErrorMessage);

            string folderId = await EnsureFolderIdAsync(tok.Value);
            if (string.IsNullOrEmpty(folderId))
                return DriveOpResult<List<DriveClipItem>>.Fail("Google Drive CCA_Events 폴더를 열 수 없습니다. Google Drive API 활성화 여부를 확인하세요.");

            try
            {
                string query = $"'{folderId}' in parents and trashed = false and mimeType = 'video/mp4'";
                string url = "https://www.googleapis.com/drive/v3/files" +
                    $"?q={Uri.EscapeDataString(query)}" +
                    "&orderBy=createdTime%20desc" +
                    $"&pageSize={MaxDriveClips}" +
                    "&fields=files(id,name,size,createdTime,webViewLink,appProperties)";

                using var req = new HttpRequestMessage(HttpMethod.Get, url);
                req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", tok.Value);

                using var resp = await Http.SendAsync(req);
                string body = await resp.Content.ReadAsStringAsync();
                if (!resp.IsSuccessStatusCode)
                {
                    Log.Warn(Tag, $"ListClips HTTP {(int)resp.StatusCode}: {body}");
                    if (resp.StatusCode == HttpStatusCode.Unauthorized)
                        Preferences.Default.Set(PrefAuthorized, false);
                    return DriveOpResult<List<DriveClipItem>>.Fail($"Drive 목록 조회 실패 (HTTP {(int)resp.StatusCode})");
                }

                var list = new List<DriveClipItem>();
                using var doc = JsonDocument.Parse(body);
                if (doc.RootElement.TryGetProperty("files", out var filesEl) && filesEl.ValueKind == JsonValueKind.Array)
                {
                    foreach (var f in filesEl.EnumerateArray())
                    {
                        var item = ParseFileElement(f);
                        string cached = GetCachePathFor(item);
                        if (File.Exists(cached) && (item.SizeBytes <= 0 || new FileInfo(cached).Length == item.SizeBytes))
                            item.LocalCachedPath = cached;
                        list.Add(item);
                    }
                }
                return DriveOpResult<List<DriveClipItem>>.Success(list);
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"ListClipsAsync exception: {ex.Message}");
                ErrorReporter.Report("DriveList", ex, "ListClipsAsync");
                return DriveOpResult<List<DriveClipItem>>.Fail($"Drive 목록 조회 오류: {ex.Message}");
            }
        }

        public async Task<DriveOpResult<string>> DownloadClipAsync(DriveClipItem item, bool saveToPublicDownloads, bool interactive)
        {
            if (item == null || string.IsNullOrEmpty(item.FileId))
                return DriveOpResult<string>.Fail("잘못된 Drive 파일 정보입니다.");

            string cachePath = GetCachePathFor(item);
            bool hasValidCache = File.Exists(cachePath) && (item.SizeBytes <= 0 || new FileInfo(cachePath).Length == item.SizeBytes);

            if (!hasValidCache)
            {
                var tok = await AcquireAccessTokenAsync(interactive);
                if (!tok.Ok)
                    return tok.NeedsAuthorization
                        ? DriveOpResult<string>.AuthRequired(tok.ErrorMessage)
                        : DriveOpResult<string>.Fail(tok.ErrorMessage);

                try
                {
                    string url = $"https://www.googleapis.com/drive/v3/files/{Uri.EscapeDataString(item.FileId)}?alt=media";
                    using var req = new HttpRequestMessage(HttpMethod.Get, url);
                    req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", tok.Value);

                    using var resp = await Http.SendAsync(req, HttpCompletionOption.ResponseHeadersRead);
                    if (!resp.IsSuccessStatusCode)
                    {
                        if (resp.StatusCode == HttpStatusCode.Unauthorized)
                            Preferences.Default.Set(PrefAuthorized, false);
                        return DriveOpResult<string>.Fail($"Drive 다운로드 실패 (HTTP {(int)resp.StatusCode})");
                    }

                    string tmpPath = cachePath + ".tmp";
                    await using (var src = await resp.Content.ReadAsStreamAsync())
                    await using (var dst = File.Create(tmpPath))
                    {
                        await src.CopyToAsync(dst);
                    }
                    if (File.Exists(cachePath))
                        File.Delete(cachePath);
                    File.Move(tmpPath, cachePath);
                }
                catch (Exception ex)
                {
                    Log.Warn(Tag, $"DownloadClipAsync exception: {ex.Message}");
                    ErrorReporter.Report("DriveDownload", ex, "DownloadClipAsync");
                    return DriveOpResult<string>.Fail($"다운로드 오류: {ex.Message}");
                }
            }

            item.LocalCachedPath = cachePath;

            if (saveToPublicDownloads)
            {
                string publicPath = SaveToPublicDownloads(cachePath, string.IsNullOrWhiteSpace(item.Name) ? $"CCA_{item.FileId}.mp4" : item.Name);
                if (!string.IsNullOrEmpty(publicPath))
                    return DriveOpResult<string>.Success(publicPath);
            }

            return DriveOpResult<string>.Success(cachePath);
        }

        public async Task<DriveOpResult<bool>> DeleteClipAsync(string fileId, bool interactive)
        {
            if (string.IsNullOrEmpty(fileId))
                return DriveOpResult<bool>.Fail("삭제할 파일 ID가 없습니다.");

            var tok = await AcquireAccessTokenAsync(interactive);
            if (!tok.Ok)
                return tok.NeedsAuthorization
                    ? DriveOpResult<bool>.AuthRequired(tok.ErrorMessage)
                    : DriveOpResult<bool>.Fail(tok.ErrorMessage);

            try
            {
                string url = $"https://www.googleapis.com/drive/v3/files/{Uri.EscapeDataString(fileId)}";
                using var req = new HttpRequestMessage(HttpMethod.Delete, url);
                req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", tok.Value);

                using var resp = await Http.SendAsync(req);
                if (!resp.IsSuccessStatusCode && resp.StatusCode != HttpStatusCode.NotFound)
                    return DriveOpResult<bool>.Fail($"Drive 삭제 실패 (HTTP {(int)resp.StatusCode})");

                // 로컬 캐시 파일도 함께 정리
                try
                {
                    foreach (var f in Directory.GetFiles(CacheDirectory, $"{fileId}_*"))
                        File.Delete(f);
                }
                catch
                {
                }
                return DriveOpResult<bool>.Success(true);
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"DeleteClipAsync exception: {ex.Message}");
                return DriveOpResult<bool>.Fail($"삭제 오류: {ex.Message}");
            }
        }

        private async Task<DriveOpResult<string>> AcquireAccessTokenAsync(bool interactive)
        {
            await authGate.WaitAsync();
            try
            {
                var activity = MainActivity.activity;
                if (activity == null || activity.IsFinishing || activity.IsDestroyed)
                    return DriveOpResult<string>.Fail("앱 화면이 활성화되어 있지 않습니다.");

                var builder = AuthorizationRequest.InvokeBuilder()
                    .SetRequestedScopes(new List<Scope> { new Scope(DriveFileScope) });

                if (!string.IsNullOrWhiteSpace(User.EMail))
                    builder.SetAccount(new Account(User.EMail, "com.google"));

                var request = builder.Build();
                var client = Identity.GetAuthorizationClient(activity);

                var taskListener = new GmsTaskAwaiter<AuthorizationResult>();
                activity.RunOnUiThread(() =>
                {
                    try
                    {
                        client.Authorize(request).AddOnCompleteListener(taskListener);
                    }
                    catch (Exception ex)
                    {
                        taskListener.Fail(ex);
                    }
                });

                var result = await taskListener.Task.WaitAsync(TimeSpan.FromSeconds(15));
                if (result == null)
                    return DriveOpResult<string>.Fail("Google Drive 인증 응답이 비어 있습니다.");

                if (result.HasResolution)
                {
                    if (!interactive)
                    {
                        Preferences.Default.Set(PrefAuthorized, false);
                        return DriveOpResult<string>.AuthRequired();
                    }

                    var pending = result.PendingIntent;
                    if (pending == null)
                        return DriveOpResult<string>.Fail("Google Drive 권한 동의 화면을 열 수 없습니다.");

                    var consentIntent = await activity.LaunchDriveAuthConsentAsync(pending);
                    if (consentIntent == null)
                        return DriveOpResult<string>.Fail("Google Drive 권한 동의가 취소되었습니다.");

                    var resolved = client.GetAuthorizationResultFromIntent(consentIntent);
                    string resolvedToken = resolved?.AccessToken;
                    if (string.IsNullOrWhiteSpace(resolvedToken))
                        return DriveOpResult<string>.Fail("Google Drive 액세스 토큰을 받지 못했습니다.");

                    Preferences.Default.Set(PrefAuthorized, true);
                    return DriveOpResult<string>.Success(resolvedToken);
                }

                string token = result.AccessToken;
                if (string.IsNullOrWhiteSpace(token))
                    return DriveOpResult<string>.AuthRequired();

                Preferences.Default.Set(PrefAuthorized, true);
                return DriveOpResult<string>.Success(token);
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"AcquireAccessTokenAsync failed: {ex.Message}");
                ErrorReporter.Report("DriveAuth", ex, $"interactive={interactive}");
                return DriveOpResult<string>.Fail($"Google Drive 인증 오류: {ex.Message}");
            }
            finally
            {
                authGate.Release();
            }
        }

        private async Task<string> EnsureFolderIdAsync(string accessToken)
        {
            string emailKey = User.EMail ?? "";
            if (!string.IsNullOrEmpty(cachedFolderId) && string.Equals(cachedFolderEmail, emailKey, StringComparison.OrdinalIgnoreCase))
                return cachedFolderId;

            try
            {
                string query = $"name = '{FolderName}' and mimeType = '{FolderMime}' and trashed = false";
                string searchUrl = $"https://www.googleapis.com/drive/v3/files?q={Uri.EscapeDataString(query)}&pageSize=1&fields=files(id,name)";
                using (var req = new HttpRequestMessage(HttpMethod.Get, searchUrl))
                {
                    req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", accessToken);
                    using var resp = await Http.SendAsync(req);
                    string body = await resp.Content.ReadAsStringAsync();
                    if (resp.IsSuccessStatusCode)
                    {
                        using var doc = JsonDocument.Parse(body);
                        if (doc.RootElement.TryGetProperty("files", out var files) &&
                            files.ValueKind == JsonValueKind.Array &&
                            files.GetArrayLength() > 0)
                        {
                            string id = files[0].GetProperty("id").GetString();
                            if (!string.IsNullOrEmpty(id))
                            {
                                cachedFolderId = id;
                                cachedFolderEmail = emailKey;
                                return id;
                            }
                        }
                    }
                    else
                    {
                        Log.Warn(Tag, $"Folder search failed HTTP {(int)resp.StatusCode}: {body}");
                    }
                }

                string createJson = JsonSerializer.Serialize(new Dictionary<string, string>
                {
                    ["name"] = FolderName,
                    ["mimeType"] = FolderMime,
                });
                using (var req = new HttpRequestMessage(HttpMethod.Post, "https://www.googleapis.com/drive/v3/files?fields=id"))
                {
                    req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", accessToken);
                    req.Content = new StringContent(createJson, Encoding.UTF8, "application/json");
                    using var resp = await Http.SendAsync(req);
                    string body = await resp.Content.ReadAsStringAsync();
                    if (resp.IsSuccessStatusCode)
                    {
                        using var doc = JsonDocument.Parse(body);
                        string id = doc.RootElement.GetProperty("id").GetString();
                        if (!string.IsNullOrEmpty(id))
                        {
                            cachedFolderId = id;
                            cachedFolderEmail = emailKey;
                            return id;
                        }
                    }
                    else
                    {
                        Log.Warn(Tag, $"Folder create failed HTTP {(int)resp.StatusCode}: {body}");
                    }
                }
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"EnsureFolderIdAsync exception: {ex.Message}");
            }
            return null;
        }

        private static async System.Threading.Tasks.Task PruneOldDriveClipsAsync(string accessToken, string folderId)
        {
            try
            {
                string query = $"'{folderId}' in parents and trashed = false and mimeType = 'video/mp4'";
                string url = $"https://www.googleapis.com/drive/v3/files?q={Uri.EscapeDataString(query)}&orderBy=createdTime%20desc&pageSize=80&fields=files(id)";
                using var req = new HttpRequestMessage(HttpMethod.Get, url);
                req.Headers.Authorization = new AuthenticationHeaderValue("Bearer", accessToken);
                using var resp = await Http.SendAsync(req);
                if (!resp.IsSuccessStatusCode)
                    return;

                string body = await resp.Content.ReadAsStringAsync();
                using var doc = JsonDocument.Parse(body);
                if (!doc.RootElement.TryGetProperty("files", out var files) || files.ValueKind != JsonValueKind.Array)
                    return;

                int idx = 0;
                foreach (var f in files.EnumerateArray())
                {
                    if (idx++ < MaxDriveClips)
                        continue;
                    string id = f.GetProperty("id").GetString();
                    if (string.IsNullOrEmpty(id))
                        continue;
                    using var del = new HttpRequestMessage(HttpMethod.Delete, $"https://www.googleapis.com/drive/v3/files/{Uri.EscapeDataString(id)}");
                    del.Headers.Authorization = new AuthenticationHeaderValue("Bearer", accessToken);
                    using var _ = await Http.SendAsync(del);
                }
            }
            catch
            {
            }
        }

        private static string SaveToPublicDownloads(string sourcePath, string fileName)
        {
            try
            {
                var ctx = AndroidApp.Context;
                if (ctx == null)
                    return null;

                if (Build.VERSION.SdkInt >= BuildVersionCodes.Q)
                {
                    var values = new ContentValues();
                    values.Put(MediaStore.IMediaColumns.DisplayName, fileName);
                    values.Put(MediaStore.IMediaColumns.MimeType, "video/mp4");
                    values.Put(MediaStore.IMediaColumns.RelativePath, Android.OS.Environment.DirectoryDownloads + "/CCA_Events");

                    var resolver = ctx.ContentResolver;
                    var uri = resolver?.Insert(MediaStore.Downloads.ExternalContentUri, values);
                    if (uri != null)
                    {
                        using var outStream = resolver.OpenOutputStream(uri);
                        using var inStream = File.OpenRead(sourcePath);
                        if (outStream != null)
                        {
                            inStream.CopyTo(outStream);
                            return $"Downloads/CCA_Events/{fileName}";
                        }
                    }
                }
                else
                {
                    var dlDir = Android.OS.Environment.GetExternalStoragePublicDirectory(Android.OS.Environment.DirectoryDownloads);
                    if (dlDir != null)
                    {
                        string targetDir = Path.Combine(dlDir.AbsolutePath, "CCA_Events");
                        Directory.CreateDirectory(targetDir);
                        string targetPath = Path.Combine(targetDir, fileName);
                        File.Copy(sourcePath, targetPath, overwrite: true);
                        return targetPath;
                    }
                }
            }
            catch (Exception ex)
            {
                Log.Warn(Tag, $"SaveToPublicDownloads ignored: {ex.Message}");
            }
            return null;
        }

        private static DriveClipItem ParseFileElement(JsonElement el)
        {
            var item = new DriveClipItem
            {
                FileId = el.TryGetProperty("id", out var idEl) ? (idEl.GetString() ?? "") : "",
                Name = el.TryGetProperty("name", out var nameEl) ? (nameEl.GetString() ?? "") : "",
                WebViewLink = el.TryGetProperty("webViewLink", out var linkEl) ? (linkEl.GetString() ?? "") : "",
            };

            if (string.IsNullOrEmpty(item.WebViewLink) && !string.IsNullOrEmpty(item.FileId))
                item.WebViewLink = $"https://drive.google.com/file/d/{item.FileId}/view";

            if (el.TryGetProperty("size", out var sizeEl))
            {
                if (sizeEl.ValueKind == JsonValueKind.String && long.TryParse(sizeEl.GetString(), out long sz))
                    item.SizeBytes = sz;
                else if (sizeEl.ValueKind == JsonValueKind.Number && sizeEl.TryGetInt64(out long szNum))
                    item.SizeBytes = szNum;
            }

            if (el.TryGetProperty("createdTime", out var ctEl) && ctEl.ValueKind == JsonValueKind.String &&
                DateTimeOffset.TryParse(ctEl.GetString(), out var dto))
            {
                item.CreatedUtcMs = dto.ToUnixTimeMilliseconds();
            }

            if (el.TryGetProperty("appProperties", out var props) && props.ValueKind == JsonValueKind.Object)
            {
                if (props.TryGetProperty("cca_cam", out var camEl))
                    item.CamName = camEl.GetString() ?? "";
                if (props.TryGetProperty("cca_type", out var typeEl) && int.TryParse(typeEl.GetString(), out int t))
                    item.AlertType = t;
                if (props.TryGetProperty("cca_level", out var lvEl) && int.TryParse(lvEl.GetString(), out int lv))
                    item.Level = lv;
                if (props.TryGetProperty("cca_ts", out var tsEl) && long.TryParse(tsEl.GetString(), out long ts) && ts > 0)
                    item.CreatedUtcMs = ts;
            }

            if (string.IsNullOrWhiteSpace(item.CamName))
            {
                if (item.Name.Contains("_SOUND_", StringComparison.OrdinalIgnoreCase))
                    item.AlertType = (int)AlertEventType.AlertSound;
                item.CamName = Path.GetFileNameWithoutExtension(item.Name);
            }

            return item;
        }

        private static string GetCachePathFor(DriveClipItem item)
        {
            string safeName = SanitizeFileToken(string.IsNullOrWhiteSpace(item.Name) ? "clip.mp4" : item.Name);
            if (!safeName.EndsWith(".mp4", StringComparison.OrdinalIgnoreCase))
                safeName += ".mp4";
            return Path.Combine(CacheDirectory, $"{item.FileId}_{safeName}");
        }

        private static string SanitizeFileToken(string raw)
        {
            var sb = new StringBuilder(raw.Length);
            foreach (char c in raw)
            {
                if (char.IsLetterOrDigit(c) || c == '_' || c == '-' || c == '.')
                    sb.Append(c);
                else if (c == ' ')
                    sb.Append('_');
            }
            return sb.Length > 0 ? sb.ToString() : "clip";
        }

        private static void WriteUtf8(Stream s, string text)
        {
            byte[] b = Encoding.UTF8.GetBytes(text);
            s.Write(b, 0, b.Length);
        }

        private sealed class GmsTaskAwaiter<T> : Java.Lang.Object, IOnCompleteListener where T : Java.Lang.Object
        {
            private readonly TaskCompletionSource<T> tcs = new(TaskCreationOptions.RunContinuationsAsynchronously);
            public Task<T> Task => tcs.Task;

            public void Fail(Exception ex) => tcs.TrySetException(ex);

            public void OnComplete(Android.Gms.Tasks.Task task)
            {
                if (task == null)
                {
                    tcs.TrySetResult(null);
                    return;
                }
                if (task.IsSuccessful)
                {
                    tcs.TrySetResult(task.Result as T);
                }
                else
                {
                    var ex = task.Exception;
                    tcs.TrySetException(new InvalidOperationException(ex?.Message ?? "Google Play Services task failed."));
                }
            }
        }
    }
}

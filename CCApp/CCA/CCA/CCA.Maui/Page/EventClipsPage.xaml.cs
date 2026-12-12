using System;
using System.Collections.Generic;
using System.IO;
using System.Threading.Tasks;
using CCA.Navigation;
using DependencyHelper;

namespace CCA.Page;

public partial class EventClipsPage : PopupPage
{
    public sealed class EventRow
    {
        public EventHistoryEntry Entry { get; init; }
        public string TitleLine => $"{Entry.AlertTitle} ({Entry.Level}%) · {Entry.CamName}";
        public string TimeDisplay => Entry.HasPlayableClip
            ? (Entry.IsUploadedToDrive ? $"{Entry.TimeDisplay} · 15초 클립 · Drive 저장됨" : $"{Entry.TimeDisplay} · 15초 클립")
            : Entry.TimeDisplay;
        public bool HasClip => Entry.HasPlayableClip;
        public bool CanUpload => Entry.HasPlayableClip && !Entry.IsUploadedToDrive;
    }

    public sealed class DriveRow
    {
        public DriveClipItem Item { get; init; }
        public string TitleLine => Item.TitleLine;
        public string SubtitleDisplay => !string.IsNullOrEmpty(Item.LocalCachedPath) && File.Exists(Item.LocalCachedPath)
            ? $"{Item.SubtitleLine} · 캐시됨"
            : Item.SubtitleLine;
    }

    private bool showingDriveTab;
    private bool driveBusy;
    private bool initialDriveLoadPending;
    private readonly List<DriveClipItem> driveClips = new();

    public EventClipsPage(bool startOnDriveTab = false)
    {
        InitializeComponent();
        showingDriveTab = startOnDriveTab;
        initialDriveLoadPending = startOnDriveTab;
        UpdateDriveStatusCard();
        UpdateTabButtons();
        ReloadLocal();
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        EventHistoryStore.Changed += OnHistoryChanged;
        GoogleDriveClips.StatusChanged += OnDriveStatusChanged;
        UpdateDriveStatusCard();
        ReloadLocal();

        if (initialDriveLoadPending)
        {
            initialDriveLoadPending = false;
            _ = LoadDriveClipsAsync(interactiveAuth: !GoogleDriveClips.IsAuthorized);
        }
        else if (showingDriveTab && !driveBusy)
        {
            _ = LoadDriveClipsAsync(interactiveAuth: false);
        }
    }

    protected override void OnDisappearing()
    {
        EventHistoryStore.Changed -= OnHistoryChanged;
        GoogleDriveClips.StatusChanged -= OnDriveStatusChanged;
        base.OnDisappearing();
    }

    private void OnHistoryChanged()
    {
        MainThread.BeginInvokeOnMainThread(ReloadLocal);
    }

    private void OnDriveStatusChanged()
    {
        MainThread.BeginInvokeOnMainThread(UpdateDriveStatusCard);
    }

    private void UpdateDriveStatusCard()
    {
        bool authed = GoogleDriveClips.IsAuthorized;
        bool autoUp = GoogleDriveClips.AutoUploadEnabled;
        string acct = string.IsNullOrWhiteSpace(User.EMail) ? "" : $" ({User.EMail})";

        if (authed)
        {
            DriveStatusTitle.Text = $"Google Drive 연결됨{acct}";
            DriveStatusDetail.Text = autoUp
                ? "감지 녹화 시 CCA_Events 폴더에 자동 업로드되어 시청자 기기에서도 바로 볼 수 있습니다."
                : "자동 업로드가 꺼져 있습니다. 로컬 기록에서 수동 업로드하거나 Drive 영상을 조회할 수 있습니다.";
            DriveAuthButton.Text = "권한 재확인";
        }
        else
        {
            DriveStatusTitle.Text = "Google Drive 미연결 (권한 필요)";
            DriveStatusDetail.Text = "권한 연결을 누르면 송신 카메라 클립이 Drive에 자동 저장되고 시청자도 불러와 재생할 수 있습니다.";
            DriveAuthButton.Text = "권한 연결";
        }

        AutoUploadButton.Text = autoUp ? "자동업로드 ON" : "자동업로드 OFF";
    }

    private void UpdateTabButtons()
    {
        LocalListCard.IsVisible = !showingDriveTab;
        DriveListCard.IsVisible = showingDriveTab;
        ClearAllButton.IsVisible = !showingDriveTab;

        LocalTabButton.Style = (Style)Application.Current.Resources[showingDriveTab ? "SecondaryButton" : "PrimaryButton"];
        DriveTabButton.Style = (Style)Application.Current.Resources[showingDriveTab ? "PrimaryButton" : "SecondaryButton"];
    }

    private void ReloadLocal()
    {
        var list = EventHistoryStore.GetAll();
        var rows = new List<EventRow>(list.Count);
        foreach (var item in list)
            rows.Add(new EventRow { Entry = item });

        EventListView.ItemsSource = null;
        EventListView.ItemsSource = rows;
        EmptyLabel.IsVisible = rows.Count == 0;
        LocalTabButton.Text = $"로컬 기록 ({rows.Count})";
    }

    private void RenderDriveList()
    {
        var rows = new List<DriveRow>(driveClips.Count);
        foreach (var item in driveClips)
            rows.Add(new DriveRow { Item = item });

        DriveListView.ItemsSource = null;
        DriveListView.ItemsSource = rows;
        DriveEmptyLabel.IsVisible = !driveBusy && rows.Count == 0;
        DriveTabButton.Text = $"Google Drive ({rows.Count})";
    }

    private void SetDriveBusy(bool busy, string message = null)
    {
        driveBusy = busy;
        DriveBusyBar.IsVisible = busy;
        if (!string.IsNullOrEmpty(message))
            DriveBusyLabel.Text = message;
        if (busy)
            DriveEmptyLabel.IsVisible = false;
    }

    private async Task LoadDriveClipsAsync(bool interactiveAuth)
    {
        if (driveBusy)
            return;

        SetDriveBusy(true, "Google Drive(CCA_Events) 목록 불러오는 중...");
        try
        {
            var res = await GoogleDriveClips.ListClipsAsync(interactive: interactiveAuth);
            UpdateDriveStatusCard();

            if (!res.Ok)
            {
                driveClips.Clear();
                DriveEmptyLabel.Text = res.NeedsAuthorization
                    ? "Google Drive 권한 연결 후 송신 카메라가 올린 영상을 불러올 수 있습니다."
                    : res.ErrorMessage;
                DependencyService.Get<MethodExt>()?.ShowToast(res.ErrorMessage);
                return;
            }

            driveClips.Clear();
            if (res.Value != null)
                driveClips.AddRange(res.Value);
            DriveEmptyLabel.Text = "Google Drive(CCA_Events)에 저장된 감지 영상이 없습니다.";
        }
        finally
        {
            SetDriveBusy(false);
            RenderDriveList();
        }
    }

    private async void OnDriveAuthClicked(object sender, EventArgs e)
    {
        if (driveBusy)
            return;

        SetDriveBusy(true, "Google Drive 권한 요청 중...");
        try
        {
            var res = await GoogleDriveClips.AuthorizeInteractiveAsync();
            UpdateDriveStatusCard();
            if (res.Ok)
            {
                DependencyService.Get<MethodExt>()?.ShowToast("Google Drive 권한이 연결되었습니다.");
                showingDriveTab = true;
                UpdateTabButtons();
            }
            else
            {
                DependencyService.Get<MethodExt>()?.ShowToast(res.ErrorMessage);
                return;
            }
        }
        finally
        {
            SetDriveBusy(false);
        }

        await LoadDriveClipsAsync(interactiveAuth: false);
    }

    private void OnToggleAutoUploadClicked(object sender, EventArgs e)
    {
        GoogleDriveClips.AutoUploadEnabled = !GoogleDriveClips.AutoUploadEnabled;
        UpdateDriveStatusCard();
        string msg = GoogleDriveClips.AutoUploadEnabled
            ? "감지 녹화 Google Drive 자동 업로드가 켜졌습니다."
            : "감지 녹화 Google Drive 자동 업로드가 꺼졌습니다.";
        DependencyService.Get<MethodExt>()?.ShowToast(msg);
    }

    private async void OnOpenDriveFolderClicked(object sender, EventArgs e)
    {
        try
        {
            await Launcher.Default.OpenAsync(new Uri(GoogleDriveClips.FolderUrl));
        }
        catch (Exception ex)
        {
            ErrorReporter.Report("DriveOpen", ex, "OpenFolder");
            DependencyService.Get<MethodExt>()?.ShowToast("Google Drive를 열 수 없습니다.");
        }
    }

    private void OnLocalTabClicked(object sender, EventArgs e)
    {
        showingDriveTab = false;
        UpdateTabButtons();
        ReloadLocal();
    }

    private async void OnDriveTabClicked(object sender, EventArgs e)
    {
        showingDriveTab = true;
        UpdateTabButtons();
        await LoadDriveClipsAsync(interactiveAuth: !GoogleDriveClips.IsAuthorized);
    }

    private async void OnRefreshDriveClicked(object sender, EventArgs e)
    {
        showingDriveTab = true;
        UpdateTabButtons();
        await LoadDriveClipsAsync(interactiveAuth: true);
    }

    private async void OnUploadLocalClipClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: EventHistoryEntry entry } || !entry.HasPlayableClip || driveBusy)
            return;

        DependencyService.Get<MethodExt>()?.ShowToast("Google Drive로 업로드 중...");
        var res = await GoogleDriveClips.UploadClipAsync(
            entry.ClipPath,
            entry.CamName,
            (AlertEventType)entry.AlertType,
            entry.Level,
            entry.TimestampUtcMs,
            interactive: true);
        UpdateDriveStatusCard();

        if (res.Ok && res.Value != null)
        {
            EventHistoryStore.UpdateDriveInfo(entry.ClipPath, res.Value.FileId, res.Value.WebViewLink);
            DependencyService.Get<MethodExt>()?.ShowToast("Google Drive 업로드 완료");
        }
        else
        {
            DependencyService.Get<MethodExt>()?.ShowToast(res.ErrorMessage);
        }
    }

    private async void OnPlayClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: EventHistoryEntry entry } || !entry.HasPlayableClip)
            return;

        await OpenLocalVideoAsync(entry.ClipPath, $"{entry.CamName} - {entry.AlertTitle}");
    }

    private async void OnPlayDriveClipClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: DriveClipItem item } || driveBusy)
            return;

        await DownloadAndPlayDriveClipAsync(item);
    }

    private async void OnDownloadDriveClipClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: DriveClipItem item } || driveBusy)
            return;

        await SaveDriveClipToDownloadsAsync(item);
    }

    private async void OnManageDriveClipClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: DriveClipItem item } || driveBusy)
            return;

        string choice = await DisplayActionSheetAsync(
            item.TitleLine,
            "취소",
            "Google Drive에서 삭제",
            "다운로드 후 재생",
            "기기에 다운로드 (Downloads/CCA_Events)",
            "Google Drive에서 확인");

        switch (choice)
        {
            case "다운로드 후 재생":
                await DownloadAndPlayDriveClipAsync(item);
                break;
            case "기기에 다운로드 (Downloads/CCA_Events)":
                await SaveDriveClipToDownloadsAsync(item);
                break;
            case "Google Drive에서 확인":
                await OpenDriveItemInBrowserAsync(item);
                break;
            case "Google Drive에서 삭제":
            {
                bool ok = await DisplayAlertAsync("Drive 영상 삭제", $"'{item.Name}' 파일을 Google Drive에서 삭제할까요?", "삭제", "취소");
                if (!ok)
                    return;

                SetDriveBusy(true, "Google Drive에서 삭제 중...");
                try
                {
                    var res = await GoogleDriveClips.DeleteClipAsync(item.FileId, interactive: true);
                    if (res.Ok)
                    {
                        driveClips.RemoveAll(x => x.FileId == item.FileId);
                        DependencyService.Get<MethodExt>()?.ShowToast("Google Drive에서 삭제되었습니다.");
                    }
                    else
                    {
                        DependencyService.Get<MethodExt>()?.ShowToast(res.ErrorMessage);
                    }
                }
                finally
                {
                    SetDriveBusy(false);
                    RenderDriveList();
                }
                break;
            }
        }
    }

    private async Task DownloadAndPlayDriveClipAsync(DriveClipItem item)
    {
        SetDriveBusy(true, $"영상 다운로드 중... ({item.SizeDisplay})");
        try
        {
            var res = await GoogleDriveClips.DownloadClipAsync(item, saveToPublicDownloads: false, interactive: true);
            if (!res.Ok || string.IsNullOrEmpty(res.Value))
            {
                DependencyService.Get<MethodExt>()?.ShowToast(res.ErrorMessage);
                return;
            }

            RenderDriveList();
            await OpenLocalVideoAsync(res.Value, item.TitleLine);
        }
        finally
        {
            SetDriveBusy(false);
            RenderDriveList();
        }
    }

    private async Task SaveDriveClipToDownloadsAsync(DriveClipItem item)
    {
        SetDriveBusy(true, $"기기에 다운로드 중... ({item.SizeDisplay})");
        try
        {
            var res = await GoogleDriveClips.DownloadClipAsync(item, saveToPublicDownloads: true, interactive: true);
            if (res.Ok)
                DependencyService.Get<MethodExt>()?.ShowToast($"다운로드 완료: {res.Value}");
            else
                DependencyService.Get<MethodExt>()?.ShowToast(res.ErrorMessage);
        }
        finally
        {
            SetDriveBusy(false);
            RenderDriveList();
        }
    }

    private static async Task OpenDriveItemInBrowserAsync(DriveClipItem item)
    {
        try
        {
            string url = !string.IsNullOrWhiteSpace(item.WebViewLink)
                ? item.WebViewLink
                : $"https://drive.google.com/file/d/{item.FileId}/view";
            await Launcher.Default.OpenAsync(new Uri(url));
        }
        catch (Exception ex)
        {
            ErrorReporter.Report("DriveOpen", ex, "OpenClip");
            DependencyService.Get<MethodExt>()?.ShowToast("Google Drive 링크를 열 수 없습니다.");
        }
    }

    private static async Task OpenLocalVideoAsync(string path, string title)
    {
        try
        {
            await Launcher.Default.OpenAsync(new OpenFileRequest
            {
                Title = title,
                File = new ReadOnlyFile(path, "video/mp4"),
            });
        }
        catch (Exception ex)
        {
            ErrorReporter.Report("EventClip", ex, "PlayClip");
            DependencyService.Get<MethodExt>()?.ShowToast("영상 플레이어를 열 수 없습니다.");
        }
    }

    private void OnDeleteClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: EventHistoryEntry entry })
            return;
        EventHistoryStore.Remove(entry);
    }

    private async void OnClearAllClicked(object sender, EventArgs e)
    {
        bool ok = await DisplayAlertAsync("전체 삭제", "이 기기에 저장된 감지 알림과 로컬 녹화 클립을 모두 삭제할까요?", "삭제", "취소");
        if (ok)
            EventHistoryStore.ClearAll();
    }

    private async void OnCloseClicked(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.PopAsync();
    }
}

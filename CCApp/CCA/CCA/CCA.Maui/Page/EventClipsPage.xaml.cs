using System;
using System.Collections.Generic;
using System.IO;
using CCA.Navigation;
using DependencyHelper;

namespace CCA.Page;

public partial class EventClipsPage : PopupPage
{
    public sealed class EventRow
    {
        public EventHistoryEntry Entry { get; init; }
        public string TitleLine => $"{Entry.AlertTitle} ({Entry.Level}%) · {Entry.CamName}";
        public string TimeDisplay => Entry.HasPlayableClip ? $"{Entry.TimeDisplay} · 15초 클립" : Entry.TimeDisplay;
        public bool HasClip => Entry.HasPlayableClip;
    }

    public EventClipsPage()
    {
        InitializeComponent();
        Reload();
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        EventHistoryStore.Changed += OnHistoryChanged;
        Reload();
    }

    protected override void OnDisappearing()
    {
        EventHistoryStore.Changed -= OnHistoryChanged;
        base.OnDisappearing();
    }

    private void OnHistoryChanged()
    {
        MainThread.BeginInvokeOnMainThread(Reload);
    }

    private void Reload()
    {
        var list = EventHistoryStore.GetAll();
        var rows = new List<EventRow>(list.Count);
        foreach (var item in list)
            rows.Add(new EventRow { Entry = item });

        EventListView.ItemsSource = null;
        EventListView.ItemsSource = rows;
        EmptyLabel.IsVisible = rows.Count == 0;
    }

    private async void OnPlayClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: EventHistoryEntry entry } || !entry.HasPlayableClip)
            return;

        try
        {
            await Launcher.Default.OpenAsync(new OpenFileRequest
            {
                Title = $"{entry.CamName} - {entry.AlertTitle}",
                File = new ReadOnlyFile(entry.ClipPath, "video/mp4"),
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
        bool ok = await DisplayAlertAsync("전체 삭제", "저장된 감지 알림과 녹화 클립을 모두 삭제할까요?", "삭제", "취소");
        if (ok)
            EventHistoryStore.ClearAll();
    }

    private async void OnCloseClicked(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.PopAsync();
    }
}

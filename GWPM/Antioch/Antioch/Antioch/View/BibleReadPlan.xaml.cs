using Antioch.Util;
using Microsoft.Maui.Controls;
using System.Linq;

namespace Antioch.View;

public partial class BibleReadPlan : ContentView
{
    private bool ready;

    public BibleReadPlan()
    {
        InitializeComponent();
        RefreshData();
    }

    public void RefreshData()
    {
        ready = false;
        var books = BibleInfo.List.Where(book => book.MaxChapterSize > 0).ToArray();
        var plan = LocalDataStore.ReadBibleReadPlan();

        Book.ItemDisplayBinding = new Binding(nameof(BibleTableInfo.Name));
        Book.ItemsSource = books;
        var savedBook = books.FirstOrDefault(book => book.Name == plan?.BibleName);
        Book.SelectedItem = savedBook ?? books.FirstOrDefault();
        StartTime.Date = plan?.StartTime.Date ?? DateTime.Today;
        BeginChapter.Text = (savedBook != null && plan.BeginChapter > 0 ? plan.BeginChapter : 1).ToString();
        ReadChapterCount.Text = (plan?.Count is >= 1 and <= 100 ? plan.Count : 3).ToString();

        ready = true;
        UpdatePreview();
    }

    private void BookChanged(object sender, EventArgs e)
    {
        if (!ready)
            return;

        BeginChapter.Text = "1";
        UpdatePreview();
    }

    private void NumberChanged(object sender, TextChangedEventArgs e) => UpdatePreview();

    private void DateChanged(object sender, DateChangedEventArgs e) => UpdatePreview();

    private void UpdatePreview()
    {
        if (!ready)
            return;

        SaveStatus.IsVisible = false;
        ChapterLabel.Text = Book.SelectedItem is BibleTableInfo book
            ? $"시작 장 (1–{book.MaxChapterSize})"
            : "시작 장";

        var schedule = ReadSchedule(out string error);
        ScheduleSaveButton.IsEnabled = schedule != null;
        TotalLabel.Text = schedule == null ? "—" : $"{schedule.Chapters:N0}장";
        EndDateLabel.Text = schedule == null ? "—" : $"{schedule.End:yyyy.MM.dd}";
        SummaryLabel.Text = schedule == null
            ? error
            : $"{schedule.Book.Name} {schedule.FirstChapter}장부터 매일 {schedule.DailyCount}장 · {schedule.Days:N0}일";
    }

    private Schedule ReadSchedule(out string error)
    {
        if (Book.SelectedItem is not BibleTableInfo book)
        {
            error = "시작할 성경을 선택해 주세요.";
            return null;
        }

        if (!int.TryParse(BeginChapter.Text, out int first) || first < 1 || first > book.MaxChapterSize)
        {
            error = $"시작 장은 1~{book.MaxChapterSize} 사이로 입력해 주세요.";
            return null;
        }

        if (!int.TryParse(ReadChapterCount.Text, out int daily) || daily < 1 || daily > 100)
        {
            error = "하루 분량은 1~100장 사이로 입력해 주세요.";
            return null;
        }

        if (StartTime.Date is not DateTime start)
        {
            error = "시작일을 선택해 주세요.";
            return null;
        }

        int chapters = BibleInfo.List.Where(item => item.Id >= book.Id).Sum(item => item.MaxChapterSize) - first + 1;
        int days = (chapters + daily - 1) / daily;
        error = null;
        return new Schedule(book, first, daily, start.Date, start.Date.AddDays(days - 1), chapters, days);
    }

    private async void OnButtonClicked(object sender, EventArgs e)
    {
        var schedule = ReadSchedule(out _);
        if (schedule == null)
            return;

        try
        {
            LocalDataStore.InsertBibleReadPlan(schedule.Start, schedule.Book.Name, schedule.DailyCount, schedule.FirstChapter);
            SaveStatus.Text = "읽기 계획을 저장했습니다.";
            SaveStatus.IsVisible = true;
        }
        catch (System.IO.IOException)
        {
            await App.Current.Windows[0].Page.DisplayAlertAsync("계획 저장", "읽기 계획을 저장하지 못했습니다.", "확인");
        }
        catch (UnauthorizedAccessException)
        {
            await App.Current.Windows[0].Page.DisplayAlertAsync("계획 저장", "읽기 계획을 저장하지 못했습니다.", "확인");
        }
    }

    private sealed record Schedule(BibleTableInfo Book, int FirstChapter, int DailyCount,
        DateTime Start, DateTime End, int Chapters, int Days);
}

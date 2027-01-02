using BibleQuiz.Network;
using BibleQuiz.Quiz;

namespace BibleQuiz.Views;

/// <summary>오늘의 퀴즈 상태와 랭킹. 이 화면을 열 때만 서버에 접속한다.</summary>
public sealed class DailyPage : ContentPage
{
    private static readonly (QUIZ_PERIOD Value, string Name)[] Periods =
        [(QUIZ_PERIOD.QuizToday, "오늘"), (QUIZ_PERIOD.QuizYesterday, "어제"), (QUIZ_PERIOD.QuizWeek, "이번 주")];

    private readonly VerticalStackLayout _status = new() { Spacing = 12 };
    private readonly VerticalStackLayout _ranking = new() { Spacing = 8 };
    private readonly VerticalStackLayout _online = new() { Spacing = 16, IsVisible = false };
    private QUIZ_PERIOD _period = QUIZ_PERIOD.QuizToday;
    private QUIZ_DAILY_INFO? _info;
    private bool _busy;

    public DailyPage()
    {
        BackgroundColor = Ui.Background;
        SafeAreaEdges = SafeAreaEdges.Container;
        NavigationPage.SetHasNavigationBar(this, false);

        _online.Add(Ui.Heading("랭킹"));
        _online.Add(Ui.Selector(Periods, _period, columns: 3, value => { _period = value; LoadRanking(); }));
        _online.Add(_ranking);
        _online.Add(Ui.SubButton("별명 바꾸기", ChangeName));
        _online.Add(Ui.Button("내 랭킹 기록 지우기", Colors.Transparent, Ui.Wrong, Delete));
        Content = new ScrollView
        {
            Content = new VerticalStackLayout
            {
                Padding = 24,
                Spacing = 16,
                Children =
                {
                    Ui.Title("오늘의 퀴즈"),
                    Ui.Body($"날마다 모두가 같은 {QuestionBank.DailyCount}문제를 풉니다. 많이 맞힌 사람, 맞힌 수가 같으면 빨리 푼 사람이 앞섭니다. 설명을 읽는 시간은 재지 않습니다."),
                    _status,
                    _online,
                    Ui.SubButton("처음으로", async () => await Navigation.PopToRootAsync()),
                },
            },
        };
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        _busy = false;
        Load();
    }

    private async void Load()
    {
        if (_busy)
            return;
        _busy = true;
        ShowStatus(new ActivityIndicator { IsRunning = true, Color = Ui.Primary });
        try
        {
            (_info, string? notice) = await DailyService.RefreshAsync();
            ShowInfo(_info, notice);
            _online.IsVisible = true;
            LoadRanking();
        }
        catch (QuizServerException ex)
        {
            _online.IsVisible = false;
            ShowStatus(Ui.Card(Ui.Body(ex.Message)), Ui.PrimaryButton("다시 시도", Load));
        }
        finally
        {
            _busy = false;
        }
    }

    private void ShowStatus(params View[] views)
    {
        _status.Children.Clear();
        foreach (var view in views)
            _status.Add(view);
    }

    private void ShowInfo(QUIZ_DAILY_INFO info, string? notice)
    {
        var lines = new VerticalStackLayout { Spacing = 6 };
        var views = new List<View>();
        if (notice != null)
            views.Add(Ui.Body(notice));
        views.Add(Ui.Card(lines));

        var run = App.Current.Progress.Daily is { } daily && daily.Date == info.VarDate ? daily : null;
        lines.Add(Ui.Heading($"{info.VarDate / 100 % 100}월 {info.VarDate % 100}일"));
        if (info.VarDone)
        {
            lines.Add(Ui.Heading($"{QuestionBank.DailyCount}문제 중 {info.VarCorrect}문제 정답"));
            lines.Add(Ui.Body($"{TimeText(info.VarTimeMs)} · {info.VarPlayers}명 중 {info.VarRank}등"));
        }
        else
            lines.Add(Ui.Body(info.VarPlayers == 0 ? "아직 아무도 풀지 않았습니다." : $"지금까지 {info.VarPlayers}명이 풀었습니다."));
        if (info.VarStreak > 0)
            lines.Add(Ui.Body($"{info.VarStreak}일째 이어서 푸는 중"));
        lines.Add(Ui.Body($"내 별명: {info.VarName}"));

        if (info.VarDone || run is { Results.Count: >= QuestionBank.DailyCount })
            lines.Add(Ui.Body("내일 새 문제가 나옵니다. 틀린 문제는 오답 노트에 있습니다."));
        else
            views.Add(Ui.PrimaryButton(run is { Results.Count: > 0 } ? $"이어서 풀기 ({run.Results.Count}/{QuestionBank.DailyCount})" : "시작하기", Start));
        ShowStatus([.. views]);
    }

    private async void Start()
    {
        if (_busy || _info == null)
            return;
        _busy = true;
        int date = _info.VarDate;
        var bank = await App.Current.Bank;
        var questions = await Task.Run(() => bank.PickDaily(date));
        if (App.Current.Progress.Daily?.Date != date)
            App.Current.Progress.StartDaily(date);
        await Navigation.PushAsync(new QuizPage(questions, fromNotes: false, daily: true));
    }

    private async void LoadRanking()
    {
        var period = _period;
        _ranking.Children.Clear();
        _ranking.Add(new ActivityIndicator { IsRunning = true, Color = Ui.Primary });
        View[] rows;
        try
        {
            var ranking = await DailyService.RankingAsync(period);
            rows = ranking.VarRanks.Count == 0 ? [Ui.Body("아직 기록이 없습니다.")] :
                [Ui.Body($"{ranking.VarPlayers}명 참여"), .. ranking.VarRanks.Select(rank => Row(rank, period))];
        }
        catch (QuizServerException ex)
        {
            rows = [Ui.Body(ex.Message), Ui.SubButton("랭킹 다시 불러오기", LoadRanking)];
        }
        if (period != _period)   // 기다리는 사이에 다른 기간을 골랐다.
            return;
        _ranking.Children.Clear();
        foreach (var row in rows)
            _ranking.Add(row);
    }

    private static Border Row(QUIZ_RANK rank, QUIZ_PERIOD period)
    {
        var grid = new Grid
        {
            ColumnSpacing = 10,
            ColumnDefinitions = { new ColumnDefinition(GridLength.Auto), new ColumnDefinition(GridLength.Star), new ColumnDefinition(GridLength.Auto) },
        };
        var place = Ui.Heading($"{rank.VarRank}");
        place.MinimumWidthRequest = 32;
        var name = Ui.Body(rank.VarMine ? $"{rank.VarName} (나)" : rank.VarName);
        name.TextColor = Ui.Text;
        string days = period == QUIZ_PERIOD.QuizWeek ? $"{rank.VarDays}일 · " : "";
        var score = Ui.Body($"{days}{rank.VarCorrect}문제 · {TimeText(rank.VarTimeMs)}");
        score.FontSize = 14;
        View[] cells = [place, name, score];
        for (int i = 0; i < cells.Length; i++)
        {
            cells[i].VerticalOptions = LayoutOptions.Center;
            grid.Add(cells[i], i);
        }
        var card = Ui.Card(grid, rank.VarMine ? Ui.PrimarySoft : null);
        card.Padding = new Thickness(16, 10);
        return card;
    }

    private static string TimeText(long ms) => ms < 60_000 ? $"{ms / 1000}초" : $"{ms / 60_000}분 {ms / 1000 % 60}초";

    private async void ChangeName()
    {
        if (_busy)
            return;
        _busy = true;
        try
        {
            var name = await DisplayPromptAsync("별명 바꾸기", "랭킹에서 모두에게 보입니다. 실명이나 연락처는 쓰지 마세요.", "저장", "취소", maxLength: 10);
            if (string.IsNullOrWhiteSpace(name))
                return;
            await DailyService.SetNameAsync(name.Trim());
        }
        catch (QuizServerException ex)
        {
            await DisplayAlertAsync("별명 바꾸기", ex.Message, "확인");
            return;
        }
        finally
        {
            _busy = false;
        }
        Load();
    }

    private async void Delete()
    {
        if (_busy)
            return;
        _busy = true;
        try
        {
            if (!await DisplayAlertAsync("내 랭킹 기록 지우기", "서버에 있는 점수, 이어서 푼 날 수, 별명을 모두 지웁니다. 되돌릴 수 없습니다.", "지우기", "취소"))
                return;
            await DailyService.DeleteAccountAsync();
            await DisplayAlertAsync("내 랭킹 기록 지우기", "모두 지웠습니다.", "확인");
        }
        catch (QuizServerException ex)
        {
            await DisplayAlertAsync("내 랭킹 기록 지우기", ex.Message, "확인");
            return;
        }
        finally
        {
            _busy = false;
        }
        await Navigation.PopToRootAsync();
    }
}

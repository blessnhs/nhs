using System.Diagnostics;
using BibleQuiz.Quiz;
using Microsoft.Maui.Layouts;

namespace BibleQuiz.Views;

/// <summary>문제를 하나씩 푸는 화면. 답을 고르면 바로 정답과 구절을 보여 준다.</summary>
public sealed class QuizPage : ContentPage
{
    private readonly IReadOnlyList<Question> _questions;
    private readonly bool _fromNotes;
    private readonly bool _daily;
    private readonly Stopwatch _time = new();   // 답을 고르는 시간만 잰다. 설명을 읽는 동안은 멈춘다.
    private readonly List<Question> _wrong = [];
    private readonly Label _count = Ui.Body("");
    private readonly ProgressBar _bar = new() { ProgressColor = Ui.Primary };
    private readonly VerticalStackLayout _body = new() { Padding = new Thickness(24, 8, 24, 24), Spacing = 16 };
    private readonly ScrollView _scroll;
    private readonly Button _next;
    private int _index;
    private bool _answered;
    private bool _leaving;

    /// <param name="fromNotes">오답 노트에서 다시 푸는 것이면 true. 맞히면 오답 노트에서 빠진다.</param>
    /// <param name="daily">오늘의 퀴즈면 true. Progress.Daily 에 적힌 다음 문제부터 푼다.</param>
    public QuizPage(IReadOnlyList<Question> questions, bool fromNotes, bool daily = false)
    {
        _questions = questions;
        _fromNotes = fromNotes;
        _daily = daily;
        if (daily)
            _index = App.Current.Progress.Daily!.Results.Count;
        BackgroundColor = Ui.Background;
        SafeAreaEdges = SafeAreaEdges.Container;
        NavigationPage.SetHasNavigationBar(this, false);

        var close = Ui.Button("그만하기", Colors.Transparent, Ui.SubText, Leave);
        close.FontSize = 15;
        close.MinimumHeightRequest = 44;
        _count.VerticalOptions = LayoutOptions.Center;
        var top = new Grid
        {
            Padding = new Thickness(24, 8, 12, 4),
            ColumnDefinitions = { new ColumnDefinition(GridLength.Star), new ColumnDefinition(GridLength.Auto) },
            RowDefinitions = { new RowDefinition(GridLength.Auto), new RowDefinition(GridLength.Auto) },
        };
        top.Add(_count, 0);
        top.Add(close, 1);
        _bar.Margin = new Thickness(0, 0, 12, 0);
        top.Add(_bar, 0, 1);
        top.SetColumnSpan(_bar, 2);

        _scroll = new ScrollView { Content = _body };
        _next = Ui.PrimaryButton("", Next);
        _next.Margin = new Thickness(24, 8, 24, 16);
        var layout = new Grid
        {
            RowDefinitions = { new RowDefinition(GridLength.Auto), new RowDefinition(GridLength.Star), new RowDefinition(GridLength.Auto) },
        };
        layout.Add(top, 0, 0);
        layout.Add(_scroll, 0, 1);
        layout.Add(_next, 0, 2);
        Content = layout;
        Show();
    }

    protected override bool OnBackButtonPressed()
    {
        Leave();
        return true;
    }

    private async void Leave()
    {
        if (_leaving)
            return;
        _leaving = true;
        if (await DisplayAlertAsync("그만하기", _daily ? "오늘 안에 다시 들어오면 이어서 풀 수 있습니다. 그만할까요?" : "지금까지 푼 문제는 저장됩니다. 그만할까요?",
            "그만하기", "계속 풀기"))
        {
            if (_daily && !_answered)
                App.Current.Progress.AddDailyTime((int)_time.ElapsedMilliseconds);
            await Navigation.PopAsync();
        }
        else
            _leaving = false;
    }

    private void Show()
    {
        var question = _questions[_index];
        _answered = false;
        _count.Text = $"{_index + 1} / {_questions.Count}";
        _bar.Progress = (double)_index / _questions.Count;
        _next.Text = _index + 1 < _questions.Count ? "다음 문제" : "결과 보기";
        _next.IsVisible = false;
        _body.Children.Clear();
        _body.Add(Ui.Heading(question.Prompt));
        if (question.Text.Length > 0)
            _body.Add(Ui.Card(Ui.Scripture(question.Text)));
        if (question.Kind == QuizKind.Order)
            ShowPieces(question);
        else
            ShowChoices(question);
        _ = _scroll.ScrollToAsync(0, 0, false);
        _time.Restart();
    }

    private void ShowChoices(Question question)
    {
        var buttons = new List<Button>();
        foreach (var choice in question.Choices)
        {
            var button = Ui.Button(choice, Colors.White, Ui.Text, () => Choose(choice));
            buttons.Add(button);
            _body.Add(button);
        }

        void Choose(string chosen)
        {
            if (_answered)
                return;
            foreach (var button in buttons)
            {
                // 색을 구별하기 어려운 사람도 알 수 있게 표시를 같이 붙인다.
                if (button.Text == question.Answer)
                {
                    Ui.Paint(button, Ui.RightSoft, Ui.Right);
                    button.Text = $"○ {question.Answer}";
                }
                else if (button.Text == chosen)
                {
                    Ui.Paint(button, Ui.WrongSoft, Ui.Wrong);
                    button.Text = $"✕ {chosen}";
                }
            }
            Finish(question, chosen == question.Answer);
        }
    }

    // 조각을 누르면 위의 문장에 차례로 놓이고, 놓인 조각을 누르면 되돌아간다.
    private void ShowPieces(Question question)
    {
        var placed = new List<Button>();
        var answer = new FlexLayout { Wrap = FlexWrap.Wrap, MinimumHeightRequest = 60 };
        var hint = Ui.Body("아래 조각을 차례대로 누르세요.");
        hint.Margin = 8;
        answer.Add(hint);
        var rest = new FlexLayout { Wrap = FlexWrap.Wrap };
        Button check = null!;
        check = Ui.PrimaryButton("확인", () =>
        {
            check.IsVisible = false;
            string made = string.Join(' ', placed.Select(button => button.Text));
            bool correct = made == question.Answer;
            foreach (var button in placed)
                Ui.Paint(button, correct ? Ui.RightSoft : Ui.WrongSoft, correct ? Ui.Right : Ui.Wrong);
            Finish(question, correct);
        });
        check.IsVisible = false;
        foreach (var piece in question.Choices)
        {
            Button button = null!;
            button = Ui.Button(piece, Ui.PrimarySoft, Ui.Primary, () => Move(button));
            button.Margin = 4;
            button.Padding = new Thickness(14, 8);
            button.MinimumHeightRequest = 48;
            rest.Add(button);
        }
        _body.Add(Ui.Card(answer));
        _body.Add(rest);
        _body.Add(check);

        void Move(Button button)
        {
            if (_answered)
                return;
            if (placed.Remove(button))
            {
                answer.Remove(button);
                rest.Add(button);
            }
            else
            {
                rest.Remove(button);
                placed.Add(button);
                answer.Add(button);
            }
            hint.IsVisible = placed.Count == 0;
            check.IsVisible = placed.Count == question.Choices.Count;
        }
    }

    private async void Finish(Question question, bool correct)
    {
        _time.Stop();
        _answered = true;
        if (_daily)
            App.Current.Progress.RecordDaily(correct, (int)_time.ElapsedMilliseconds);
        App.Current.Progress.Record(question.Key, correct, _fromNotes);
        if (!correct)
            _wrong.Add(question);
        _bar.Progress = (double)(_index + 1) / _questions.Count;

        var result = Ui.Heading(correct ? "맞았습니다!" : question.Kind == QuizKind.Order ? "순서가 다릅니다." : $"정답은 '{question.Answer}'입니다.");
        result.TextColor = correct ? Ui.Right : Ui.Wrong;
        var card = Ui.Card(new VerticalStackLayout
        {
            Spacing = 8,
            Children = { result, Ui.Scripture(App.Current.Bible.Passage(question.Reference)), Ui.Body(Bible.FullName(question.Reference)) },
        }, correct ? Ui.RightSoft : Ui.WrongSoft);
        _body.Add(card);
        _next.IsVisible = true;
        SemanticScreenReader.Default.Announce(result.Text);
        await Task.Delay(100);   // 새 칸의 자리가 정해진 뒤에 내려간다.
        if (_answered)
            await _scroll.ScrollToAsync(card, ScrollToPosition.MakeVisible, true);
    }

    private async void Next()
    {
        if (!_answered || _leaving)
            return;
        if (++_index < _questions.Count)
        {
            Show();
            return;
        }
        _leaving = true;
        if (!_daily)
            Navigation.InsertPageBefore(new ResultPage(_questions.Count, _wrong), this);
        await Navigation.PopAsync();
    }
}

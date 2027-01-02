using BibleQuiz.Quiz;

namespace BibleQuiz.Views;

/// <summary>오답 노트. 틀린 문제를 모아 보고 다시 푼다.</summary>
public sealed class NotesPage : ContentPage
{
    private const int QuizCount = 10;
    private const int ListCount = 30;

    private readonly VerticalStackLayout _layout = new() { Padding = 24, Spacing = 16 };
    private List<Question> _notes = [];
    private bool _opening;

    public NotesPage()
    {
        BackgroundColor = Ui.Background;
        SafeAreaEdges = SafeAreaEdges.Container;
        NavigationPage.SetHasNavigationBar(this, false);
        Content = new ScrollView { Content = _layout };
    }

    protected override async void OnAppearing()
    {
        base.OnAppearing();
        var bank = await App.Current.Bank;
        var progress = App.Current.Progress;
        _notes = [];
        foreach (var key in progress.Notes.Reverse().ToArray())
        {
            if (bank.Make(key) is { } question)
                _notes.Add(question);
            else
                progress.RemoveNote(key);   // 문제 자료에서 빠진 문제
        }
        _layout.Children.Clear();
        _layout.Add(Ui.Title("오답 노트"));
        _layout.Add(Ui.Body(_notes.Count == 0 ? "틀린 문제가 없습니다." : $"틀린 문제 {_notes.Count}개가 있습니다. 여기서 다시 풀어 맞히면 빠집니다."));
        if (_notes.Count > 0)
            _layout.Add(Ui.PrimaryButton($"{Math.Min(QuizCount, _notes.Count)}문제 다시 풀기", Start));
        _layout.Add(Ui.SubButton("처음으로", async () => await Navigation.PopToRootAsync()));
        foreach (var question in _notes.Take(ListCount))
            _layout.Add(Describe(question));
        if (_notes.Count > ListCount)
            _layout.Add(Ui.Body($"최근에 틀린 {ListCount}개만 보입니다."));
    }

    // 오래전에 틀린 문제부터 푼다.
    private async void Start()
    {
        if (_opening)
            return;
        _opening = true;
        Navigation.InsertPageBefore(new QuizPage([.. Enumerable.Reverse(_notes).Take(QuizCount)], fromNotes: true), this);
        await Navigation.PopAsync();
    }

    /// <summary>문제, 정답, 구절을 보여 주는 칸</summary>
    public static Border Describe(Question question)
    {
        var layout = new VerticalStackLayout { Spacing = 6, Children = { Ui.Body(question.Prompt) } };
        if (question.Kind != QuizKind.Order)
        {
            var answer = Ui.Heading(question.Answer);
            answer.TextColor = Ui.Right;
            layout.Add(answer);
        }
        var text = Ui.Scripture(App.Current.Bible.Passage(question.Reference));
        text.FontSize = 16;
        layout.Add(text);
        layout.Add(Ui.Body(Bible.FullName(question.Reference)));
        return Ui.Card(layout);
    }
}

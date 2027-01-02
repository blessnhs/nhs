using BibleQuiz.Quiz;

namespace BibleQuiz.Views;

/// <summary>퀴즈 종류와 난이도를 고르는 첫 화면</summary>
public sealed class HomePage : ContentPage
{
    private const int QuestionCount = 10;

    private static readonly (QuizKind Value, string Name)[] Kinds =
    [
        (QuizKind.Mixed, "골고루"), (QuizKind.Blank, "빈칸 채우기"), (QuizKind.Book, "어느 책일까"),
        (QuizKind.Order, "순서 맞추기"), (QuizKind.Trivia, "인물·사건"),
    ];

    private static readonly (QuizLevel Value, string Name)[] Levels =
        [(QuizLevel.Easy, "쉬움"), (QuizLevel.Normal, "보통"), (QuizLevel.Hard, "어려움")];

    private readonly Label _stats = Ui.Body("");
    private readonly Button _notes;
    private QuizKind _kind = (QuizKind)Preferences.Default.Get("kind", (int)QuizKind.Mixed);
    private QuizLevel _level = (QuizLevel)Preferences.Default.Get("level", (int)QuizLevel.Easy);
    private bool _opening;

    public HomePage()
    {
        BackgroundColor = Ui.Background;
        SafeAreaEdges = SafeAreaEdges.Container;
        NavigationPage.SetHasNavigationBar(this, false);
        _notes = Ui.SubButton("", () => Open(new NotesPage()));
        var credit = Ui.Body("본문: 성경전서 개역한글판");
        credit.FontSize = 13;
        credit.HorizontalTextAlignment = TextAlignment.Center;
        Content = new ScrollView
        {
            Content = new VerticalStackLayout
            {
                Padding = 24,
                Spacing = 18,
                Children =
                {
                    Ui.Title("성경 퀴즈"),
                    _stats,
                    Ui.Heading("어떤 문제를 풀까요?"),
                    Selector(Kinds, _kind, columns: 2, value => { _kind = value; Preferences.Default.Set("kind", (int)value); }),
                    Ui.Heading("난이도"),
                    Selector(Levels, _level, columns: 3, value => { _level = value; Preferences.Default.Set("level", (int)value); }),
                    Ui.PrimaryButton($"{QuestionCount}문제 시작", Start),
                    _notes,
                    credit,
                },
            },
        };
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        _opening = false;
        var progress = App.Current.Progress;
        _stats.Text = progress.Answered == 0 ? "성경 말씀으로 만든 퀴즈를 풀어 보세요." :
            $"지금까지 {progress.Answered}문제를 풀어 {progress.Correct}문제를 맞혔습니다. (정답률 {100 * progress.Correct / progress.Answered}%)";
        _notes.Text = $"오답 노트 ({progress.Notes.Count})";
        _notes.IsVisible = progress.Notes.Count > 0;
    }

    private async void Start()
    {
        if (_opening)
            return;
        _opening = true;
        var bank = await App.Current.Bank;
        await Navigation.PushAsync(new QuizPage(bank.Pick(_kind, _level, QuestionCount, App.Current.Progress.Recent), fromNotes: false));
    }

    private async void Open(Page page)
    {
        if (_opening)
            return;
        _opening = true;
        await Navigation.PushAsync(page);
    }

    // 하나만 고르는 단추 묶음
    private static Grid Selector<T>((T Value, string Name)[] items, T selected, int columns, Action<T> changed) where T : notnull
    {
        var grid = new Grid { ColumnSpacing = 10, RowSpacing = 10 };
        for (int i = 0; i < columns; i++)
            grid.ColumnDefinitions.Add(new ColumnDefinition(GridLength.Star));
        var buttons = new List<Button>();
        for (int i = 0; i < items.Length; i++)
        {
            if (i % columns == 0)
                grid.RowDefinitions.Add(new RowDefinition(GridLength.Auto));
            int index = i;
            var button = Ui.SubButton(items[i].Name, () => { Show(index); changed(items[index].Value); });
            buttons.Add(button);
            grid.Add(button, i % columns, i / columns);
        }
        Show(Math.Max(0, Array.FindIndex(items, item => item.Value.Equals(selected))));
        return grid;

        void Show(int index)
        {
            for (int i = 0; i < buttons.Count; i++)
            {
                bool on = i == index;
                Ui.Paint(buttons[i], on ? Ui.PrimarySoft : Colors.White, on ? Ui.Primary : Ui.SubText);
                buttons[i].BorderColor = Ui.Primary;
                buttons[i].BorderWidth = on ? 2 : 0;
                SemanticProperties.SetDescription(buttons[i], on ? $"{items[i].Name}, 선택됨" : items[i].Name);
            }
        }
    }
}

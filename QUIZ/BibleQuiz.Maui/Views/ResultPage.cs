using BibleQuiz.Quiz;

namespace BibleQuiz.Views;

/// <summary>한 판을 마친 결과와 틀린 문제</summary>
public sealed class ResultPage : ContentPage
{
    public ResultPage(int count, IReadOnlyList<Question> wrong)
    {
        BackgroundColor = Ui.Background;
        SafeAreaEdges = SafeAreaEdges.Container;
        NavigationPage.SetHasNavigationBar(this, false);
        int correct = count - wrong.Count;
        var layout = new VerticalStackLayout
        {
            Padding = 24,
            Spacing = 16,
            Children =
            {
                Ui.Title($"{count}문제 중 {correct}문제 정답"),
                Ui.Body(wrong.Count == 0 ? "모두 맞혔습니다. 참 잘하셨습니다!" : "틀린 문제는 오답 노트에 담아 두었습니다."),
            },
        };
        if (wrong.Count > 0)
            layout.Add(Ui.PrimaryButton("틀린 문제 다시 풀기", () => Retry(wrong)));
        layout.Add(wrong.Count > 0 ? Ui.SubButton("처음으로", Home) : Ui.PrimaryButton("처음으로", Home));
        foreach (var question in wrong)
            layout.Add(NotesPage.Describe(question));
        Content = new ScrollView { Content = layout };
    }

    private async void Home() => await Navigation.PopToRootAsync();

    private async void Retry(IReadOnlyList<Question> wrong)
    {
        var bank = await App.Current.Bank;
        Navigation.InsertPageBefore(new QuizPage([.. wrong.Select(question => bank.Make(question.Key)!)], fromNotes: false), this);
        await Navigation.PopAsync();
    }
}

using BibleQuiz.Network;
using BibleQuiz.Quiz;
using BibleQuiz.Views;

namespace BibleQuiz;

public sealed class App : Application
{
    public App() => UserAppTheme = AppTheme.Light;

    public static new App Current => (App)Application.Current!;

    /// <summary>문제 자료. 성경 본문을 읽는 데 시간이 걸려 뒤에서 한 번만 읽는다.</summary>
    public Task<QuestionBank> Bank { get; } = Task.Run(LoadBankAsync);

    /// <summary>성경 본문. <see cref="Bank"/>를 기다린 뒤에 쓴다.</summary>
    public Bible Bible => Bank.Result.Bible;

    public Progress Progress { get; } = new(Path.Combine(FileSystem.AppDataDirectory, "progress.json"));

    public QuizServer Server { get; } = new("blessnhs.iptime.org", 20000);

    protected override Window CreateWindow(IActivationState? activationState) =>
        new(new NavigationPage(new HomePage()) { BarBackgroundColor = Ui.Background, BarTextColor = Ui.Text });

    // App 생성자가 끝나기 전에 실행될 수 있으므로 여기서 Current 를 쓰면 안 된다.
    private static async Task<QuestionBank> LoadBankAsync()
    {
        using var text = new StreamReader(await FileSystem.OpenAppPackageFileAsync("KRV.txt"));
        using var verses = new StreamReader(await FileSystem.OpenAppPackageFileAsync("verses.txt"));
        using var words = new StreamReader(await FileSystem.OpenAppPackageFileAsync("words.txt"));
        using var trivia = new StreamReader(await FileSystem.OpenAppPackageFileAsync("trivia.txt"));
        return new QuestionBank(Bible.Load(text), verses, words, trivia);
    }
}

using Microsoft.Maui.Controls.Shapes;

namespace SafeFamily;

/// <summary>화면들이 같이 쓰는 색과 부품</summary>
public static class Ui
{
    public static readonly Color Primary = Color.FromArgb("#2F6FED");
    public static readonly Color Background = Color.FromArgb("#F4F6FA");
    public static readonly Color Text = Color.FromArgb("#1B2430");
    public static readonly Color SubText = Color.FromArgb("#5C6878");
    public static readonly Color Danger = Color.FromArgb("#C93636");
    public static readonly Color Online = Color.FromArgb("#1E8E5A");

    public static Label Title(string text) => new() { Text = text, FontSize = 24, FontAttributes = FontAttributes.Bold, TextColor = Text };

    public static Label Body(string text) => new() { Text = text, FontSize = 16, TextColor = SubText, LineHeight = 1.3 };

    public static Button PrimaryButton(string text, Func<Task> action) => MakeButton(text, Primary, Colors.White, action);

    public static Button SubButton(string text, Func<Task> action) => MakeButton(text, Colors.White, Primary, action);

    public static Button DangerButton(string text, Func<Task> action) => MakeButton(text, Colors.Transparent, Danger, action);

    public static Button AlarmButton(string text, Func<Task> action) => MakeButton(text, Danger, Colors.White, action);

    public static Border Card(View content) => new()
    {
        Content = content,
        Padding = 16,
        BackgroundColor = Colors.White,
        StrokeThickness = 0,
        StrokeShape = new RoundRectangle { CornerRadius = 16 },
    };

    private static Button MakeButton(string text, Color background, Color foreground, Func<Task> action)
    {
        var button = new Button
        {
            Text = text,
            FontSize = 17,
            FontAttributes = FontAttributes.Bold,
            BackgroundColor = background,
            TextColor = foreground,
            CornerRadius = 14,
            MinimumHeightRequest = 52,
        };
        button.Clicked += async (_, _) =>
        {
            button.IsEnabled = false;   // 응답을 기다리는 동안 두 번 눌리지 않게
            try
            {
                await action();
            }
            catch (IOException)
            {
                await AlertAsync("서버에 연결할 수 없습니다. 인터넷 연결을 확인하고 다시 시도해 주세요.");
            }
            catch (InvalidOperationException ex)
            {
                await AlertAsync(ex.Message);
            }
            finally
            {
                button.IsEnabled = true;
            }
        };
        return button;
    }

    /// <summary>UTC 밀리초 시각을 "3분 전"처럼 쓴다.</summary>
    public static string Ago(long utcMs)
    {
        var at = DateTimeOffset.FromUnixTimeMilliseconds(utcMs).ToLocalTime();
        var ago = DateTimeOffset.Now - at;
        return ago.TotalMinutes < 1 ? "방금" :
            ago.TotalHours < 1 ? $"{(int)ago.TotalMinutes}분 전" :
            at.Date == DateTime.Today ? $"오늘 {at:HH:mm}" : $"{at:M월 d일 HH:mm}";
    }

    public static Task AlertAsync(string message) =>
        CurrentPage?.DisplayAlertAsync("알림", message, "확인") ?? Task.CompletedTask;

    public static Task<bool> ConfirmAsync(string title, string message, string accept) =>
        CurrentPage?.DisplayAlertAsync(title, message, accept, "취소") ?? Task.FromResult(false);

    private static Page? CurrentPage
    {
        get
        {
            var page = Application.Current?.Windows.FirstOrDefault()?.Page;
            return page?.Navigation.ModalStack.LastOrDefault() ?? page;
        }
    }
}

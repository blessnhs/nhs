namespace SafeFamily.Views;

public sealed class LoginPage : ContentPage
{
    /// <param name="reason">로그아웃된 이유. 없으면 null</param>
    public LoginPage(string? reason)
    {
        BackgroundColor = Ui.Background;
        var layout = new VerticalStackLayout
        {
            Padding = 32,
            Spacing = 20,
            VerticalOptions = LayoutOptions.Center,
            Children =
            {
                Ui.Title("자녀 안심"),
                Ui.Body("가족끼리 서로의 안전을 확인하는 앱입니다.\n부모님과 자녀 모두 각자의 구글 계정으로 로그인해 주세요."),
            },
        };
        if (reason != null)
            layout.Add(new Label { Text = reason, FontSize = 15, TextColor = Ui.Danger });
        layout.Add(Ui.PrimaryButton("구글 계정으로 로그인", () => App.Current.SignInAsync()));
        Content = layout;
    }
}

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
                Ui.Body("가족끼리 서로의 안전을 확인하는 앱입니다.\n구글 계정이 없으면 게스트로 시작할 수 있습니다."),
            },
        };
        if (reason != null)
            layout.Add(new Label { Text = reason, FontSize = 15, TextColor = Ui.Danger });
        layout.Add(Ui.PrimaryButton("구글 계정으로 로그인", () => App.Current.SignInAsync()));
        layout.Add(Ui.SubButton("게스트로 시작", () => App.Current.SignInAsGuestAsync()));
        layout.Add(new Label
        {
            Text = "게스트 계정은 이 폰에서만 쓸 수 있습니다. 폰을 초기화하거나 바꾸면 가족에 다시 참여해야 합니다.",
            FontSize = 14,
            TextColor = Ui.SubText,
        });
        Content = layout;
    }
}

namespace SafeFamily.Views;

/// <summary>서버에 연결하고 가족 정보를 받는 동안 보이는 화면</summary>
public sealed class WaitPage : ContentPage
{
    public WaitPage()
    {
        BackgroundColor = Ui.Background;
        Content = new VerticalStackLayout
        {
            Padding = 32,
            Spacing = 20,
            VerticalOptions = LayoutOptions.Center,
            Children =
            {
                new ActivityIndicator { IsRunning = true, Color = Ui.Primary },
                new Label { Text = "서버에 연결하고 있습니다…", FontSize = 16, TextColor = Ui.SubText, HorizontalTextAlignment = TextAlignment.Center },
                Ui.DangerButton("로그아웃", () => { App.Current.SignOut(); return Task.CompletedTask; }),
            },
        };
    }
}

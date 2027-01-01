using SafeFamily.Network;

namespace SafeFamily.Views;

/// <summary>아직 가족이 없을 때: 새로 만들거나 초대 코드로 참여</summary>
public sealed class StartPage : ContentPage
{
    public StartPage()
    {
        NavigationPage.SetHasNavigationBar(this, false);
        BackgroundColor = Ui.Background;
        Content = new ScrollView
        {
            Content = new VerticalStackLayout
            {
                Padding = 24,
                Spacing = 16,
                VerticalOptions = LayoutOptions.Center,
                Children =
                {
                    Ui.Title("누가 사용하는 폰인가요?"),
                    Ui.Card(new VerticalStackLayout
                    {
                        Spacing = 12,
                        Children =
                        {
                            Ui.Body("부모님 폰이면 먼저 가족을 만들고 자녀를 초대하세요."),
                            Ui.PrimaryButton("부모 – 새 가족 만들기", CreateAsync),
                        },
                    }),
                    Ui.Card(new VerticalStackLayout
                    {
                        Spacing = 12,
                        Children =
                        {
                            Ui.Body("자녀 폰이거나 다른 보호자에게 초대받았다면 코드를 입력하세요."),
                            Ui.SubButton("초대 코드로 참여하기", () => Navigation.PushAsync(new JoinPage())),
                        },
                    }),
                    Ui.DangerButton("로그아웃", () => { App.Current.SignOut(); return Task.CompletedTask; }),
                },
            },
        };
    }

    private static async Task CreateAsync()
    {
        var result = await App.Current.Family.CreateFamilyAsync();
        if (result != SAFE_RESULT.SafeOk)
            await Ui.AlertAsync(FamilyService.Describe(result));
    }
}

using SafeFamily.Network;

namespace SafeFamily.Views;

/// <summary>초대 코드 입력 → 초대한 사람 확인(자녀는 위치 공유 동의) → 참여</summary>
public sealed class JoinPage : ContentPage
{
    private readonly Entry _code;
    private readonly VerticalStackLayout _confirm = new() { Spacing = 14, IsVisible = false };

    public JoinPage()
    {
        Title = "초대 코드로 참여";
        BackgroundColor = Ui.Background;
        _code = new Entry
        {
            Placeholder = "예: ABCD-2345",
            FontSize = 26,
            MaxLength = 9,
            TextColor = Ui.Text,
            HorizontalTextAlignment = TextAlignment.Center,
            Keyboard = Keyboard.Create(KeyboardFlags.CapitalizeCharacter),
        };
        _code.TextChanged += (_, _) => _confirm.IsVisible = false;

        Content = new ScrollView
        {
            Content = new VerticalStackLayout
            {
                Padding = 24,
                Spacing = 16,
                Children =
                {
                    Ui.Body("부모님 폰에 보이는 8자리 코드를 입력하세요."),
                    Ui.Card(_code),
                    Ui.PrimaryButton("코드 확인", CheckAsync),
                    _confirm,
                },
            },
        };
    }

    private async Task CheckAsync()
    {
        var typed = _code.Text?.Trim() ?? "";
        var invite = await App.Current.Family.CheckInviteAsync(typed);
        if (invite.VarResult != SAFE_RESULT.SafeOk)
        {
            await Ui.AlertAsync(FamilyService.Describe(invite.VarResult));
            return;
        }
        if (typed == (_code.Text?.Trim() ?? ""))    // 확인하는 사이에 코드를 고쳤으면 보여 주지 않는다
            ShowConfirm(invite);
    }

    private void ShowConfirm(SAFE_INVITE_CHECK_RES invite)
    {
        bool child = invite.VarRole == SAFE_ROLE.Child;
        var consent = new CheckBox { Color = Ui.Primary };
        var join = Ui.PrimaryButton("참여하기", async () =>
        {
            var result = await App.Current.Family.JoinAsync(invite.VarInviteCode, consent.IsChecked);
            if (result != SAFE_RESULT.SafeOk)
                await Ui.AlertAsync(FamilyService.Describe(result));
        });

        var card = new VerticalStackLayout { Spacing = 12 };
        card.Add(new Label
        {
            Text = $"{invite.VarInviterName} 님이 {(child ? "자녀" : "보호자")}로 초대했습니다.",
            FontSize = 19,
            FontAttributes = FontAttributes.Bold,
            TextColor = Ui.Text,
        });

        if (child)
        {
            card.Add(Ui.Body("참여한 뒤 위치 공유를 켜면 이 폰의 위치가 가족의 모든 보호자에게 보입니다. 앱을 닫아도 계속 공유되며, 앱에서 언제든 멈출 수 있습니다. 보호자가 정한 안심 구역(집, 학교 등)에 들어가거나 나가면 보호자에게 알림이 갑니다. 가족에서 나가면 저장된 위치도 지워집니다. 아는 사람이 맞는지 꼭 확인하세요."));
            var label = new Label { Text = "보호자에게 내 위치를 공유하는 데 동의합니다.", FontSize = 16, TextColor = Ui.Text, VerticalOptions = LayoutOptions.Center };
            label.GestureRecognizers.Add(new TapGestureRecognizer { Command = new Command(() => consent.IsChecked = !consent.IsChecked) });
            var row = new Grid { ColumnDefinitions = { new ColumnDefinition(GridLength.Auto), new ColumnDefinition(GridLength.Star) } };
            row.Add(consent, 0);
            row.Add(label, 1);
            card.Add(row);

            join.IsVisible = false;
            consent.CheckedChanged += (_, e) => join.IsVisible = e.Value;
        }
        else
            card.Add(Ui.Body("보호자로 참여하면 가족의 자녀를 함께 확인하고 초대할 수 있습니다."));

        card.Add(join);
        _confirm.Children.Clear();
        _confirm.Add(Ui.Card(card));
        _confirm.IsVisible = true;
    }
}

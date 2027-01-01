using SafeFamily.Network;

namespace SafeFamily.Views;

/// <summary>가족 구성원 목록. 부모는 초대와 내보내기를 할 수 있다.</summary>
public sealed class FamilyPage : ContentPage
{
    private readonly Label _status = new() { FontSize = 14 };
    private readonly VerticalStackLayout _members = new() { Spacing = 10 };
    private readonly VerticalStackLayout _invite = new() { IsVisible = false };
    private readonly VerticalStackLayout _parentActions;
    private readonly Label _childNotice = Ui.Body("이 폰은 가족과 연결되어 있습니다. 위치 공유는 아직 시작되지 않았습니다.");
    private SAFE_FAMILY_RES? _family;

    public FamilyPage()
    {
        BackgroundColor = Ui.Background;
        _parentActions = new VerticalStackLayout
        {
            Spacing = 10,
            Children =
            {
                Ui.PrimaryButton("자녀 초대하기", () => InviteAsync(SAFE_ROLE.Child)),
                Ui.SubButton("다른 보호자 초대하기", () => InviteAsync(SAFE_ROLE.Parent)),
            },
        };

        Content = new ScrollView
        {
            Content = new VerticalStackLayout
            {
                Padding = 24,
                Spacing = 16,
                Children =
                {
                    Ui.Title("우리 가족"),
                    _status,
                    _childNotice,
                    _members,
                    _invite,
                    _parentActions,
                    Ui.DangerButton("가족에서 나가기", LeaveAsync),
                    Ui.DangerButton("로그아웃", () => { App.Current.SignOut(); return Task.CompletedTask; }),
                },
            },
        };
    }

    public void Show(SAFE_FAMILY_RES family, HubState state)
    {
        _status.Text = state == HubState.Ready ? "● 서버에 연결됨" : "○ 다시 연결하는 중… 아래 내용은 마지막으로 받은 정보입니다.";
        _status.TextColor = state == HubState.Ready ? Ui.Online : Ui.Danger;
        if (family.Equals(_family))
            return;

        // 초대한 사람이 들어왔으면 코드는 이미 쓰였으므로 감춘다.
        if (_family != null && family.VarMembers.Count > _family.VarMembers.Count)
            _invite.IsVisible = false;
        _family = family;

        bool parent = family.VarMyRole == SAFE_ROLE.Parent;
        _parentActions.IsVisible = parent;
        _childNotice.IsVisible = !parent;
        _members.Children.Clear();
        foreach (var member in family.VarMembers)
            _members.Add(MemberCard(member, parent));
    }

    private static View MemberCard(SAFE_MEMBER member, bool iAmParent)
    {
        var name = new Label
        {
            Text = member.VarName + (member.VarIsMe ? " (나)" : ""),
            FontSize = 18,
            FontAttributes = FontAttributes.Bold,
            TextColor = Ui.Text,
        };
        var info = new Label
        {
            Text = $"{(member.VarRole == SAFE_ROLE.Parent ? "보호자" : "자녀")} · {(member.VarOnline ? "접속 중" : "접속 안 됨")}",
            FontSize = 14,
            TextColor = member.VarOnline ? Ui.Online : Ui.SubText,
        };
        var row = new Grid { ColumnDefinitions = { new ColumnDefinition(GridLength.Star), new ColumnDefinition(GridLength.Auto) } };
        row.Add(new VerticalStackLayout { Spacing = 2, Children = { name, info } }, 0);
        if (iAmParent && member.VarRole == SAFE_ROLE.Child)
            row.Add(Ui.DangerButton("내보내기", () => RemoveAsync(member)), 1);
        return Ui.Card(row);
    }

    private async Task InviteAsync(SAFE_ROLE role)
    {
        var res = await App.Current.Family.CreateInviteAsync(role);
        if (res.VarResult != SAFE_RESULT.SafeOk)
        {
            await Ui.AlertAsync(FamilyService.Describe(res.VarResult));
            return;
        }

        string code = res.VarInviteCode.Insert(4, "-");
        string who = role == SAFE_ROLE.Child ? "자녀" : "보호자";
        var until = DateTime.Now.AddSeconds(res.VarValidSeconds);
        _invite.Children.Clear();
        _invite.Add(Ui.Card(new VerticalStackLayout
        {
            Spacing = 10,
            Children =
            {
                Ui.Body($"{who} 폰의 '초대 코드로 참여하기'에 입력하세요."),
                new Label { Text = code, FontSize = 34, FontAttributes = FontAttributes.Bold, TextColor = Ui.Primary, HorizontalTextAlignment = TextAlignment.Center, CharacterSpacing = 2 },
                Ui.Body($"{until:HH:mm}까지 한 번만 쓸 수 있습니다. 가족에게만 알려 주세요."),
                Ui.SubButton("코드 보내기", () => Share.Default.RequestAsync(
                    new ShareTextRequest($"자녀 안심 앱 {who} 초대 코드: {code} ({until:HH:mm}까지)", "초대 코드 보내기"))),
            },
        }));
        _invite.IsVisible = true;
    }

    private static async Task RemoveAsync(SAFE_MEMBER member)
    {
        if (!await Ui.ConfirmAsync("자녀 내보내기", $"{member.VarName} 님을 가족에서 내보낼까요?", "내보내기"))
            return;
        var result = await App.Current.Family.LeaveAsync(member.VarIndex);
        if (result != SAFE_RESULT.SafeOk)
            await Ui.AlertAsync(FamilyService.Describe(result));
    }

    private async Task LeaveAsync()
    {
        bool lastParent = _family is { VarMyRole: SAFE_ROLE.Parent } family &&
            family.VarMembers.Count(m => m.VarRole == SAFE_ROLE.Parent) == 1;
        if (!await Ui.ConfirmAsync("가족에서 나가기", lastParent
                ? "마지막 보호자가 나가면 가족이 없어지고 자녀의 연결도 모두 끊깁니다. 나갈까요?"
                : "가족에서 나갈까요? 다시 들어오려면 초대 코드가 필요합니다.", "나가기"))
            return;
        var result = await App.Current.Family.LeaveAsync(null);
        if (result != SAFE_RESULT.SafeOk)
            await Ui.AlertAsync(FamilyService.Describe(result));
    }
}

using SafeFamily.Network;

namespace SafeFamily.Views;

/// <summary>가족 구성원 목록. 부모에게는 자녀의 위치 지도, SOS, 안심 구역, 초대가, 자녀에게는 SOS 보내기와 위치 공유 켜기가 보인다.</summary>
public sealed class FamilyPage : ContentPage
{
    private readonly Label _status = new() { FontSize = 14 };
    private readonly VerticalStackLayout _members = new() { Spacing = 10 };
    private readonly VerticalStackLayout _invite = new() { IsVisible = false };
    private readonly VerticalStackLayout _parentActions;
    private readonly VerticalStackLayout _sosAlarms = new() { Spacing = 8 };
    private readonly SosCard _sos = new();
    private readonly AlertCard _alerts = new();
    private readonly SharingCard _sharing = new();
    private readonly Grid _layout;
    private readonly IDispatcherTimer _timer;
    private MapView? _map;
    private SAFE_FAMILY_RES? _family;

    public FamilyPage()
    {
        BackgroundColor = Ui.Background;
        _parentActions = new VerticalStackLayout
        {
            Spacing = 10,
            Children =
            {
                Ui.SubButton("안심 구역", () => Navigation.PushModalAsync(new ZonesPage())),
                Ui.PrimaryButton("자녀 초대하기", () => InviteAsync(SAFE_ROLE.Child)),
                Ui.SubButton("다른 보호자 초대하기", () => InviteAsync(SAFE_ROLE.Parent)),
            },
        };

        var scroll = new ScrollView
        {
            Content = new VerticalStackLayout
            {
                Padding = 24,
                Spacing = 16,
                Children =
                {
                    Ui.Title("우리 가족"),
                    _status,
                    _alerts,
                    _sos,
                    _sharing,
                    _members,
                    _invite,
                    _parentActions,
                    Ui.DangerButton("가족에서 나가기", LeaveAsync),
                    Ui.DangerButton("로그아웃", SignOutAsync),
                },
            },
        };

        // 지도는 손가락으로 움직여야 하므로 스크롤되는 목록 밖에 둔다. SOS 는 늘 맨 위에 보인다.
        _layout = new Grid { RowDefinitions = { new RowDefinition(GridLength.Auto), new RowDefinition(GridLength.Auto), new RowDefinition(GridLength.Star) } };
        _layout.Add(_sosAlarms, 0, 0);
        _layout.Add(scroll, 0, 2);
        Content = _layout;

        // "3분 전" 같은 글자를 새로 고친다.
        _timer = Dispatcher.CreateTimer();
        _timer.Interval = TimeSpan.FromSeconds(30);
        _timer.Tick += (_, _) => App.Current.ShowState();
        Appearing += (_, _) => { Render(); _timer.Start(); };
        Disappearing += (_, _) => _timer.Stop();
    }

    public void Show(SAFE_FAMILY_RES family, HubState state)
    {
        _status.Text = state == HubState.Ready ? "● 서버에 연결됨" : "○ 다시 연결하는 중… 아래 내용은 마지막으로 받은 정보입니다.";
        _status.TextColor = state == HubState.Ready ? Ui.Online : Ui.Danger;
        // 초대한 사람이 들어왔으면 코드는 이미 쓰였으므로 감춘다.
        if (_family != null && family.VarMembers.Count > _family.VarMembers.Count)
            _invite.IsVisible = false;
        _family = family;
        Render();
    }

    private void Render()
    {
        if (_family is not { } family)
            return;
        bool parent = family.VarMyRole == SAFE_ROLE.Parent;
        _parentActions.IsVisible = parent;
        _sharing.IsVisible = !parent;
        _sos.IsVisible = !parent;
        _sosAlarms.Children.Clear();
        if (parent)
        {
            var children = family.VarMembers.Where(m => m.VarRole == SAFE_ROLE.Child).ToList();
            foreach (var child in children.Where(c => c.VarSos?.VarState == SAFE_SOS_STATE.SafeSosActive))
                _sosAlarms.Add(SosAlarm(child));
            _alerts.Show();
            ShowMap(children, family.VarZones);
        }
        else
        {
            var me = family.VarMembers.FirstOrDefault(m => m.VarIsMe);
            _alerts.IsVisible = false;
            _sos.Show(me?.VarSos);
            _sharing.Show(me?.VarLocation);
        }
        _members.Children.Clear();
        foreach (var member in family.VarMembers)
            _members.Add(MemberCard(member, parent));
    }

    private void ShowMap(List<SAFE_MEMBER> children, IEnumerable<SAFE_ZONE> zones)
    {
        bool visible = children.Any(MapView.HasPlace);
        if (visible && _map == null)
        {
            _map = new MapView();
            _layout.Add(_map, 0, 1);
        }
        _layout.RowDefinitions[1].Height = visible ? new GridLength(1, GridUnitType.Star) : GridLength.Auto;
        if (_map != null)
        {
            _map.IsVisible = visible;
            _map.Show(children, zones);
        }
    }

    private View SosAlarm(SAFE_MEMBER child)
    {
        var buttons = new Grid { ColumnSpacing = 8, ColumnDefinitions = { new ColumnDefinition(GridLength.Star), new ColumnDefinition(GridLength.Star) } };
        buttons.Add(Ui.SubButton("확인했습니다", () => CloseSosAsync(child)), 0);
        if (MapView.HasPlace(child))
            buttons.Add(Ui.SubButton("지도에서 보기", () => { _map?.Focus(child); return Task.CompletedTask; }), 1);
        return new VerticalStackLayout
        {
            BackgroundColor = Ui.Danger,
            Padding = 16,
            Spacing = 10,
            Children =
            {
                new Label { Text = $"SOS · {child.VarName} 님 · {Ui.Ago(child.VarSos.VarRaisedAt)}", FontSize = 20, FontAttributes = FontAttributes.Bold, TextColor = Colors.White },
                new Label { Text = "'확인했습니다'를 누르면 자녀에게 전해집니다.", FontSize = 15, TextColor = Colors.White },
                buttons,
            },
        };
    }

    private static async Task CloseSosAsync(SAFE_MEMBER child)
    {
        var result = await App.Current.Family.CloseSosAsync(child.VarIndex);
        if (result != SAFE_RESULT.SafeOk)
            await Ui.AlertAsync(FamilyService.Describe(result));
    }

    private View MemberCard(SAFE_MEMBER member, bool iAmParent)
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
        if (!iAmParent || member.VarRole != SAFE_ROLE.Child)
            return Ui.Card(row);

        var card = new VerticalStackLayout { Spacing = 8, Children = { row } };
        bool off = member.VarLocation?.VarState == SAFE_LOCATION_STATE.SafeLocationOff;
        bool place = MapView.HasPlace(member);
        card.Add(new Label
        {
            Text = (off ? "위치 공유 꺼짐" : place ? "" : "아직 위치를 공유하지 않았습니다") +
                (off && place ? " · 마지막 위치 " : "") +
                (place ? $"{Ui.Ago(member.VarLocation!.VarMeasuredAt)} · 오차 약 {Math.Max(1, Math.Round(member.VarLocation.VarAccuracy)):0}m" : ""),
            FontSize = 15,
            TextColor = off ? Ui.Danger : Ui.Text,
        });
        if (!off && member.VarLocation?.VarZoneNames.Count > 0)
            card.Add(new Label { Text = $"안심 구역: {string.Join(", ", member.VarLocation.VarZoneNames)}", FontSize = 15, TextColor = Ui.Online });
        if (place)
        {
            var buttons = new Grid { ColumnSpacing = 8, ColumnDefinitions = { new ColumnDefinition(GridLength.Star), new ColumnDefinition(GridLength.Star) } };
            buttons.Add(Ui.SubButton("지도에서 보기", () => { _map?.Focus(member); return Task.CompletedTask; }), 0);
            buttons.Add(Ui.SubButton("지도 앱 열기", () => OpenMapAppAsync(member)), 1);
            card.Add(buttons);
        }
        return Ui.Card(card);
    }

    private static async Task OpenMapAppAsync(SAFE_MEMBER member)
    {
        if (!await Map.Default.TryOpenAsync(member.VarLocation.VarLatitude, member.VarLocation.VarLongitude, new MapLaunchOptions { Name = member.VarName }))
            await Ui.AlertAsync("폰에 지도 앱이 없습니다.");
    }

    private static async Task SignOutAsync()
    {
        if (App.Current.SharingEnabled)
        {
            if (!await Ui.ConfirmAsync("로그아웃", "로그아웃하면 위치 공유도 멈춥니다. 로그아웃할까요?", "로그아웃"))
                return;
            await App.Current.StopSharingAsync();
        }
        App.Current.SignOut();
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

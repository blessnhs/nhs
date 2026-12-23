using OMOK.Baduk;
using System.Collections.ObjectModel;
using OMOK.Navigation;
using OMOK.Network;
using OMOK.Popup;

namespace OMOK.Views;

public class RoomListItem
{
    public int Id { get; set; }
    public string Name { get; set; } = "";
    public int CurrentCount { get; set; }
    public bool CanWatchBaduk { get; set; }
    public string WatchText => User.Locale == "ko" ? "관전" : "Watch";
    public string CountText => $"{CurrentCount}명";
}

public partial class LobbyPage : ContentPage
{
    private readonly ObservableCollection<RoomListItem> _rooms = new();
    private IDispatcherTimer? _lobbyPollTimer;
    private bool _inRoom = false;
    private BadukRoomPage? _hiddenBadukRoom;

    public LobbyPage()
    {
        InitializeComponent();
        RoomListView.ItemsSource = _rooms;
        RefreshBadukMatchCard();

        User.SessionUpdated += OnSessionUpdated;
        NetProcess.LoginCompleted += OnLoginCompleted;
        NetProcess.NoticeReceived += OnNoticeReceived;
        NetProcess.RoomListReceived += OnRoomListReceived;
        NetProcess.RankReceived += OnRankReceived;
        NetProcess.CreateRoomReceived += OnCreateRoomReceived;
        NetProcess.EnterRoomReceived += OnEnterRoomReceived;

        RefreshUI();
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        RefreshPuzzleProgress();
        if (User.IsLogin && !_inRoom)
            NetProcess.SendReqRoomList();

        if (_lobbyPollTimer == null)
        {
            _lobbyPollTimer = Dispatcher.CreateTimer();
            _lobbyPollTimer.Interval = TimeSpan.FromSeconds(7);
            _lobbyPollTimer.Tick += (_, _) =>
            {
                if (User.IsLogin && !_inRoom)
                    NetProcess.SendReqRoomList();
            };
        }
        _lobbyPollTimer.Start();
    }

    protected override void OnDisappearing()
    {
        _lobbyPollTimer?.Stop();
        base.OnDisappearing();
    }

    private void OnSessionUpdated()
    {
        MainThread.BeginInvokeOnMainThread(RefreshUI);
    }

    private async void OnLoginCompleted()
    {
        RefreshUI();
        if (string.IsNullOrWhiteSpace(User.myInfo.NickName))
        {
            await PopupNavigation.Instance.PushAsync(new NickNameEditPopup());
        }
        else if (User.Auto)
        {
            NetProcess.SendMatch();
            await PopupNavigation.Instance.PushAsync(new MatchInfoPopup(GameType.GameOmok, LaunchOmokAi));
        }
    }

    private void RefreshUI()
    {
        if (!string.IsNullOrEmpty(User.myInfo.PhotoPath))
            AvatarImage.Source = ImageSource.FromUri(new Uri(User.myInfo.PhotoPath));
        else
            AvatarImage.Source = "sky.png";

        if (User.IsLogin)
        {
            string name = string.IsNullOrWhiteSpace(User.myInfo.NickName) ? "닉네임 미설정" : User.myInfo.NickName;
            NameLabel.Text = name;
            LevelBadgeLabel.Text = Helper.LevelConverter(User.myInfo.level);
            RecordLabel.Text = User.Locale != "ko"
                ? $"{User.myInfo.win}W {User.myInfo.lose}L · Rank #{User.myInfo.rank}"
                : $"{User.myInfo.win}승 {User.myInfo.lose}패 · 랭킹 {User.myInfo.rank}위";
            AccountBtn.Text = User.Locale != "ko" ? "Account" : "계정";
        }
        else
        {
            NameLabel.Text = "Guest";
            LevelBadgeLabel.Text = "-";
            RecordLabel.Text = User.Locale != "ko" ? "Sign in with Google for Online" : "구글 로그인 후 온라인 대국 가능";
            AccountBtn.Text = User.Locale != "ko" ? "Sign In" : "로그인";
        }

        if (User.Locale != "ko")
        {
            MatchTitleLabel.Text = "Omok Match";
            MatchSubLabel.Text = "1:1 Online Omok";
            AiTitleLabel.Text = "Omok AI";
            AiSubLabel.Text = "Practice Gomoku / Renju";
            BadukMatchSubLabel.Text = "19x19 Online Go";
            BadukAiTitleLabel.Text = "Baduk AI";
            BadukAiSubLabel.Text = "19x19 Go Practice";
            RoomListTitle.Text = "Active Rooms";
            EmptyRoomLabel.Text = "No active rooms right now.";
            ProfileBtn.Text = "👤 Profile";
            GradeBtn.Text = "🎖️ Grade";
            HistoryBtn.Text = "📊 History";
            RankBtn.Text = "🏆 Rank";
            SettingBtn.Text = "⚙️ Setting";
        }
    }

    private void OnNoticeReceived(string notice)
    {
        NoticeLabel.Text = notice;
    }

    private async void OnWatchBadukClicked(object? sender, EventArgs e)
    {
        if (sender is Button { BindingContext: RoomListItem { CanWatchBaduk: true } room })
            await Navigation.PushModalAsync(new BadukViewerPage(room.Id, room.Name));
    }

    private void OnRoomListReceived(ROOM_LIST_RES res)
    {
        if (res.HasWatchedBadukRoom)
            return;

        _rooms.Clear();
        foreach (var room in res.VarRoomList)
        {
            _rooms.Add(new RoomListItem
            {
                Id = room.VarId,
                Name = room.VarName,
                CurrentCount = room.VarCurrentCount,
                CanWatchBaduk = room.CanWatchBaduk
            });
        }
        RoomCountLabel.Text = User.Locale != "ko" ? $"{_rooms.Count}" : $"{_rooms.Count}방";
        OnlineCountLabel.Text = User.Locale != "ko"
            ? $"{res.VarOnlineCount} players online"
            : $"현재 {res.VarOnlineCount}명이 접속 중입니다.";
    }

    private async void OnRankReceived(RANK_RES res)
    {
        await Navigation.PushModalAsync(new RankPage(res.VarRankList));
    }

    private async void OnCreateRoomReceived(CREATE_ROOM_RES res)
    {
        if (res.VarCode != ErrorCode.Success || _inRoom)
            return;

        _inRoom = true;
        await PopupNavigation.Instance.PopAllAsync(false);
        User.CurrentRoomId = res.VarRoomId;
        User.Color = eTeam.Black;
        User.IsMyTurn = true;
        User.state = PlayerState.Room;

        if (res.VarGameType == GameType.GameBaduk)
            await Navigation.PushModalAsync(new BadukRoomPage(OnBadukRoomHidden, OnBadukRoomClosed));
        else
            await Navigation.PushModalAsync(new RoomPage(() => _inRoom = false));
    }

    private async void OnEnterRoomReceived(ENTER_ROOM_RES res)
    {
        if (res.VarCode != ErrorCode.Success || _inRoom)
            return;

        _inRoom = true;
        await PopupNavigation.Instance.PopAllAsync(false);
        User.CurrentRoomId = res.VarRoomId;
        User.Color = eTeam.White;
        User.IsMyTurn = false;
        User.state = PlayerState.Room;

        if (res.VarGameType == GameType.GameBaduk)
            await Navigation.PushModalAsync(new BadukRoomPage(OnBadukRoomHidden, OnBadukRoomClosed));
        else
            await Navigation.PushModalAsync(new RoomPage(() => _inRoom = false));
    }

    private void RefreshBadukMatchCard()
    {
        BadukMatchTitleLabel.Text = _hiddenBadukRoom != null
            ? (User.Locale == "ko" ? "바둑 대국 이어하기" : "Resume Baduk")
            : (User.Locale == "ko" ? "바둑 실시간 매칭" : "Baduk Match");
        BadukMatchSubLabel.Text = _hiddenBadukRoom is { } room
            ? (User.Locale == "ko" ? $"{room.RoomId}번 방" : $"Room {room.RoomId}")
            : (User.Locale == "ko" ? "19줄 정통 바둑 1:1 대국" : "19×19 Baduk 1 vs 1");
    }


    private void OnBadukRoomHidden(BadukRoomPage room)
    {
        _hiddenBadukRoom = room;
        RefreshBadukMatchCard();

    }

    private void OnBadukRoomClosed()
    {
        _inRoom = false;
        _hiddenBadukRoom = null;
        RefreshBadukMatchCard();
    }

    private async void OnResumeBadukClicked(object? sender, EventArgs e)
    {
        if (_hiddenBadukRoom is not { } room)
            return;

        if (!User.IsLogin || User.CurrentRoomId != room.RoomId)
        {
            await DisplayAlertAsync("바둑", "기존 대국 연결을 확인할 수 없습니다.", "확인");
            return;
        }

        _hiddenBadukRoom = null;
        RefreshBadukMatchCard();
        try
        {
            await Navigation.PushModalAsync(room);
        }
        catch
        {
            OnBadukRoomHidden(room);
            throw;
        }
    }


    private async void OnProfileClicked(object? sender, EventArgs e)
    {
        if (!User.IsLogin)
        {
            DependencyService.Get<IMethodExt>()?.SwitchGoogleAccount();
            return;
        }
        await PopupNavigation.Instance.PushAsync(new ProfilePopup());
    }

    private async void OnMyGradeClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.PushAsync(new MyGradePopup());
    }

    private async void OnMatchClicked(object? sender, EventArgs e)
    {
        if (_hiddenBadukRoom != null)
        {
            OnResumeBadukClicked(sender, e);
            return;
        }


        if (!User.IsLogin)
        {
            DependencyService.Get<IMethodExt>()?.ShowToast("먼저 구글 로그인을 완료해 주세요.");
            DependencyService.Get<IMethodExt>()?.SwitchGoogleAccount();
            return;
        }

        NetProcess.SendMatch(GameType.GameOmok);
        await PopupNavigation.Instance.PushAsync(new MatchInfoPopup(GameType.GameOmok, LaunchOmokAi));
    }

    private async void LaunchOmokAi()
    {
        User.myInfo.ai_reset_flag = false;
        await Navigation.PushModalAsync(new SingleMatchPage());
    }

    private async void LaunchBadukAi()
    {
        await Navigation.PushModalAsync(new BadukAiPage());
    }

    private async void OnSingleMatchClicked(object? sender, EventArgs e)
    {
        User.myInfo.ai_reset_flag = false;
        await Navigation.PushModalAsync(new SingleMatchPage());
    }

    private async void OnBadukMatchClicked(object? sender, EventArgs e)
    {
        if (_hiddenBadukRoom != null)
        {
            OnResumeBadukClicked(sender, e);
            return;
        }


        if (!User.IsLogin)
        {
            DependencyService.Get<IMethodExt>()?.ShowToast("먼저 구글 로그인을 완료해 주세요.");
            DependencyService.Get<IMethodExt>()?.SwitchGoogleAccount();
            return;
        }

        NetProcess.SendMatch(GameType.GameBaduk);
        await PopupNavigation.Instance.PushAsync(new MatchInfoPopup(GameType.GameBaduk, LaunchBadukAi));
    }

    private void RefreshPuzzleProgress()
    {
        bool korean = User.Locale == "ko";
        int solved = BadukPuzzleProgress.SolvedCount();
        int total = BadukPuzzleCatalog.Count;
        BadukPuzzleButton.Text = korean
            ? $"AI 묘수 풀이 · 쇼츠 사활\n해결 {solved}/{total}"
            : $"AI Baduk Shorts · Tsumego\nSolved {solved}/{total}";
    }

    private async void OnBadukPuzzleClicked(object? sender, EventArgs e) =>
        await Navigation.PushModalAsync(new BadukPuzzlePage());


    private async void OnBadukAiClicked(object? sender, EventArgs e)
    {
        await Navigation.PushModalAsync(new BadukAiPage());
    }

    private async void OnHistoryClicked(object? sender, EventArgs e)
    {
        await Navigation.PushModalAsync(new RecordHistoryPage());
    }

    private void OnRankClicked(object? sender, EventArgs e)
    {
        if (!User.IsLogin)
        {
            DependencyService.Get<IMethodExt>()?.ShowToast("로그인 후 랭킹을 확인할 수 있습니다.");
            return;
        }
        NetProcess.SendRank();
    }

    private async void OnSettingClicked(object? sender, EventArgs e)
    {
        await Navigation.PushModalAsync(new SettingPage());
    }
}

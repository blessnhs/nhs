using OMOK.Controls;
using OMOK.Navigation;
using OMOK.Network;
using OMOK.Popup;

namespace OMOK.Views;

public partial class RoomPage : ContentPage
{
    private readonly CBLACKSTONE _renjuChecker = new();
    private readonly bool[,] _occupied = new bool[OmokBoardView.BoardSize, OmokBoardView.BoardSize];
    private readonly Action _onClosed;
    private IDispatcherTimer? _turnTimer;
    private bool _isClosing = false;
    private bool _gameEnded = false;

    public RoomPage(Action onClosed)
    {
        InitializeComponent();
        _onClosed = onClosed;
        _renjuChecker.initBoard();

        BoardContainer.SizeChanged += (_, _) =>
        {
            double s = Math.Min(BoardContainer.Width, BoardContainer.Height);
            if (s > 0)
            {
                BoardView.WidthRequest = s;
                BoardView.HeightRequest = s;
            }
        };

        BoardView.CellConfirmed += (_, _) => TrySubmitStone();

        NetProcess.NewUserInRoomReceived += OnNewUserInRoom;
        NetProcess.OmokMoveReceived += OnOmokMove;
        NetProcess.LeaveRoomReceived += OnLeaveRoom;
        NetProcess.GameResultReceived += OnGameResult;

        if (User.Locale != "ko")
        {
            LeaveBtn.Text = "Exit";
            PutBtn.Text = "Place";
            BlackTagLabel.Text = "Black (1st)";
            WhiteTagLabel.Text = "White (2nd)";
        }

        UpdateBattleInfo();
        UpdateTurnHighlight(eTeam.Black);
        StartTurnTimer();
    }

    private void StartTurnTimer()
    {
        User.MytrunStartTime = DateTime.Now;
        _turnTimer = Dispatcher.CreateTimer();
        _turnTimer.Interval = TimeSpan.FromMilliseconds(250);
        _turnTimer.Tick += (_, _) =>
        {
            if (_isClosing || _gameEnded)
                return;

            if (!User.IsMyTurn)
            {
                TimerLabel.Text = "--";
                TurnProgress.Progress = 1.0;
                return;
            }

            double elapsed = (DateTime.Now - User.MytrunStartTime).TotalSeconds;
            int remain = Math.Max(0, 30 - (int)elapsed);
            TimerLabel.Text = $"{remain}s";
            TurnProgress.Progress = Math.Clamp(remain / 30.0, 0.0, 1.0);

            if (elapsed >= 30.0)
            {
                User.IsMyTurn = false;
                NetProcess.SendLeaveRoom(User.CurrentRoomId);
            }
        };
        _turnTimer.Start();
    }

    private void UpdateBattleInfo()
    {
        string myName = string.IsNullOrWhiteSpace(User.myInfo.NickName) ? "Me" : User.myInfo.NickName;
        string oppName = string.IsNullOrWhiteSpace(User.OppInfo.NickName) ? "Opponent" : User.OppInfo.NickName;

        if (User.Color == eTeam.Black)
        {
            BlackNameLabel.Text = myName;
            WhiteNameLabel.Text = oppName;
            if (!string.IsNullOrEmpty(User.myInfo.PhotoPath))
                BlackAvatar.Source = ImageSource.FromUri(new Uri(User.myInfo.PhotoPath));
            if (!string.IsNullOrEmpty(User.OppInfo.PhotoPath))
                WhiteAvatar.Source = ImageSource.FromUri(new Uri(User.OppInfo.PhotoPath));
        }
        else
        {
            WhiteNameLabel.Text = myName;
            BlackNameLabel.Text = oppName;
            if (!string.IsNullOrEmpty(User.OppInfo.PhotoPath))
                BlackAvatar.Source = ImageSource.FromUri(new Uri(User.OppInfo.PhotoPath));
            if (!string.IsNullOrEmpty(User.myInfo.PhotoPath))
                WhiteAvatar.Source = ImageSource.FromUri(new Uri(User.myInfo.PhotoPath));
        }
    }

    private void UpdateTurnHighlight(eTeam turnTeam)
    {
        var activeStroke = Color.FromArgb("#F59E0B");
        var normalStroke = Color.FromArgb("#334155");

        BlackCard.Stroke = turnTeam == eTeam.Black ? activeStroke : normalStroke;
        WhiteCard.Stroke = turnTeam == eTeam.White ? activeStroke : normalStroke;

        TurnStatusLabel.Text = User.IsMyTurn
            ? (User.Locale == "ko" ? "내 차례입니다" : "Your Turn")
            : (User.Locale == "ko" ? "상대방 차례입니다" : "Opponent's Turn");
    }

    private void OnNewUserInRoom(NEW_USER_IN_ROOM_NTY nty)
    {
        if (nty.VarRoomUser == null || nty.VarRoomUser.VarIndex == User.Id)
            return;

        User.OppInfo.NickName = nty.VarRoomUser.VarName;
        User.OppInfo.PhotoPath = nty.VarRoomUser.PictureUri;
        UpdateBattleInfo();
    }

    private void OnOmokMove(OMOK_MOVE_RES res)
    {
        if (res.VarCode != ErrorCode.Success)
        {
            DependencyService.Get<IMethodExt>()?.ShowToast("둘 수 없는 위치입니다.");
            return;
        }

        int x = res.VarX;
        int y = res.VarY;
        if (x < 0 || x >= OmokBoardView.BoardSize || y < 0 || y >= OmokBoardView.BoardSize)
            return;

        eTeam stoneColor = res.VarColor == 0 ? eTeam.White : eTeam.Black;
        _occupied[y, x] = true;
        BoardView.UpdateStone(x, y, stoneColor, false);

        if (stoneColor == User.Color)
        {
            User.IsMyTurn = false;
        }
        else
        {
            User.IsMyTurn = true;
            User.MytrunStartTime = DateTime.Now;
        }

        UpdateTurnHighlight(stoneColor == eTeam.Black ? eTeam.White : eTeam.Black);
    }

    private async void OnGameResult(GAME_RESULT_NTY nty)
    {
        _gameEnded = true;
        User.IsMyTurn = false;

        bool iWon = nty.VarIndex == User.Id;
        if (iWon)
        {
            User.myInfo.win += 1;
            SQLite.InsertResultLog(DateTime.Now, $"{User.OppInfo.NickName} {Helper.LevelConverter(User.OppInfo.level)}", 1);
        }
        else
        {
            User.myInfo.lose += 1;
            SQLite.InsertResultLog(DateTime.Now, $"{User.OppInfo.NickName} {Helper.LevelConverter(User.OppInfo.level)}", 0);
        }

        User.NotifySessionUpdated();
        await PopupNavigation.Instance.PushAsync(new GameResultPopup(nty, CloseRoom));
    }

    private async void OnLeaveRoom(LEAVE_ROOM_RES res)
    {
        if (res.VarIndex == User.Id && !_isClosing)
        {
            await CloseRoomAsync();
        }
    }

    private void CloseRoom() => _ = CloseRoomAsync();

    private async Task CloseRoomAsync()
    {
        if (_isClosing)
            return;
        _isClosing = true;
        _turnTimer?.Stop();

        NetProcess.NewUserInRoomReceived -= OnNewUserInRoom;
        NetProcess.OmokMoveReceived -= OnOmokMove;
        NetProcess.LeaveRoomReceived -= OnLeaveRoom;
        NetProcess.GameResultReceived -= OnGameResult;

        if (User.state == PlayerState.Room)
        {
            NetProcess.SendLeaveRoom(User.CurrentRoomId);
            User.state = PlayerState.Lobby;
            User.CurrentRoomId = 0;
        }

        _onClosed.Invoke();
        await Navigation.PopModalAsync();
    }

    protected override bool OnBackButtonPressed()
    {
        OnLeaveClicked(this, EventArgs.Empty);
        return true;
    }

    private async void OnLeaveClicked(object? sender, EventArgs e)
    {
        if (_gameEnded)
        {
            await CloseRoomAsync();
            return;
        }
        await PopupNavigation.Instance.PushAsync(new ConfirmPopup(() => _ = CloseRoomAsync()));
    }

    private void OnLeftClicked(object? sender, EventArgs e) => BoardView.MoveAim(-1, 0);
    private void OnRightClicked(object? sender, EventArgs e) => BoardView.MoveAim(1, 0);
    private void OnUpClicked(object? sender, EventArgs e) => BoardView.MoveAim(0, -1);
    private void OnDownClicked(object? sender, EventArgs e) => BoardView.MoveAim(0, 1);

    private void OnPutStoneClicked(object? sender, EventArgs e) => TrySubmitStone();

    private void TrySubmitStone()
    {
        if (!User.IsMyTurn || _gameEnded)
            return;

        int x = BoardView.AimX;
        int y = BoardView.AimY;
        if (_occupied[y, x])
            return;

        if (User.Color == eTeam.Black)
        {
            int ret = _renjuChecker.placement(x + 1, y + 1, 0);
            if (ret == 11 || ret == 10)
            {
                DependencyService.Get<IMethodExt>()?.ShowToast("착수 금지(금수) 구역입니다.");
                return;
            }
        }

        NetProcess.SendOmokMove(x, y, User.Color, User.CurrentRoomId);
    }
}

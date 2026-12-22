using OMOK.Baduk;
using OMOK.Navigation;
using OMOK.Network;
using OMOK.Popup;

namespace OMOK.Views;

public partial class BadukRoomPage : ContentPage
{
    private readonly Action _onClosed;
    private IDispatcherTimer? _turnTimer;
    private bool _isClosing = false;
    private bool _gameEnded = false;
    private int _blackCaptures = 0;
    private int _whiteCaptures = 0;

    public BadukRoomPage(Action onClosed)
    {
        InitializeComponent();
        _onClosed = onClosed;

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
        NetProcess.BadukMoveReceived += OnBadukMove;
        NetProcess.BadukFinishReceived += OnBadukFinish;
        NetProcess.LeaveRoomReceived += OnLeaveRoom;
        NetProcess.GameResultReceived += OnGameResult;

        if (User.Locale != "ko")
        {
            LeaveBtn.Text = "Resign";
            PassBtn.Text = "Pass";
            AnalyzeBtn.Text = "Analyze";
            PutBtn.Text = "Place";
        }

        UpdateBattleInfo();
        UpdateTurnHighlight(eTeam.Black);
        StartTurnTimer();
    }

    private void StartTurnTimer()
    {
        User.MytrunStartTime = DateTime.Now;
        _turnTimer = Dispatcher.CreateTimer();
        _turnTimer.Interval = TimeSpan.FromMilliseconds(300);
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
            int remain = Math.Max(0, 60 - (int)elapsed);
            TimerLabel.Text = $"{remain}s";
            TurnProgress.Progress = Math.Clamp(remain / 60.0, 0.0, 1.0);

            if (elapsed >= 60.0)
            {
                User.IsMyTurn = false;
                NetProcess.SendBadukMove(-1, -1, isPass: true, User.CurrentRoomId);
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
        }
        else
        {
            WhiteNameLabel.Text = myName;
            BlackNameLabel.Text = oppName;
        }
    }

    private void UpdateTurnHighlight(eTeam turnTeam)
    {
        BlackCard.Stroke = turnTeam == eTeam.Black ? Color.FromArgb("#F59E0B") : Color.FromArgb("#334155");
        WhiteCard.Stroke = turnTeam == eTeam.White ? Color.FromArgb("#F59E0B") : Color.FromArgb("#334155");
        TurnStatusLabel.Text = User.IsMyTurn
            ? (User.Locale == "ko" ? "내 차례 (바둑)" : "Your Turn (Baduk)")
            : (User.Locale == "ko" ? "상대방 차례" : "Opponent's Turn");
    }

    private void OnNewUserInRoom(NEW_USER_IN_ROOM_NTY nty)
    {
        if (nty.VarRoomUser == null || nty.VarRoomUser.VarIndex == User.Id)
            return;

        User.OppInfo.NickName = nty.VarRoomUser.VarName;
        User.OppInfo.PhotoPath = nty.VarRoomUser.PictureUri;
        UpdateBattleInfo();
    }

    private void OnBadukMove(BADUK_MOVE_RES res)
    {
        if (res.VarCode != ErrorCode.Success)
        {
            DependencyService.Get<IMethodExt>()?.ShowToast("착수할 수 없는 자리입니다 (금수/패/자충수).");
            return;
        }

        eTeam stoneColor = res.VarColor == 0 ? eTeam.White : eTeam.Black;
        if (res.VarPass)
        {
            DependencyService.Get<IMethodExt>()?.ShowToast(stoneColor == eTeam.Black ? "흑 한수 쉼 (Pass)" : "백 한수 쉼 (Pass)");
        }
        else
        {
            BoardView.PlaceAndCapture(res.VarX, res.VarY, stoneColor, res.VarCapturedPos);
        }

        _blackCaptures = res.VarBlackCaptures;
        _whiteCaptures = res.VarWhiteCaptures;
        SituationBanner.IsVisible = false;
        BlackCapLabel.Text = User.Locale != "ko" ? $"Captures: {res.VarBlackCaptures}" : $"사석: {res.VarBlackCaptures}";
        WhiteCapLabel.Text = User.Locale != "ko" ? $"Captures: {res.VarWhiteCaptures} (+6.5)" : $"사석: {res.VarWhiteCaptures} (덤 6.5)";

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

    private void OnBadukFinish(BADUK_FINISH_NTY nty)
    {
        DependencyService.Get<IMethodExt>()?.ShowToast($"계가 완료 — 흑: {nty.VarBlackScore:0.#}집 vs 백: {nty.VarWhiteScore:0.#}집");
    }

    private async void OnGameResult(GAME_RESULT_NTY nty)
    {
        _gameEnded = true;
        User.IsMyTurn = false;

        bool iWon = nty.VarIndex == User.Id;
        if (iWon)
        {
            User.myInfo.win += 1;
            SQLite.InsertResultLog(DateTime.Now, $"[바둑] {User.OppInfo.NickName}", 1);
        }
        else
        {
            User.myInfo.lose += 1;
            SQLite.InsertResultLog(DateTime.Now, $"[바둑] {User.OppInfo.NickName}", 0);
        }

        User.NotifySessionUpdated();
        await PopupNavigation.Instance.PushAsync(new GameResultPopup(nty, CloseRoom));
    }

    private async void OnLeaveRoom(LEAVE_ROOM_RES res)
    {
        if (res.VarIndex == User.Id && !_isClosing)
            await CloseRoomAsync();
    }

    private void CloseRoom() => _ = CloseRoomAsync();

    private async Task CloseRoomAsync()
    {
        if (_isClosing) return;
        _isClosing = true;
        _turnTimer?.Stop();

        NetProcess.NewUserInRoomReceived -= OnNewUserInRoom;
        NetProcess.BadukMoveReceived -= OnBadukMove;
        NetProcess.BadukFinishReceived -= OnBadukFinish;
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

    private void OnPassClicked(object? sender, EventArgs e)
    {
        if (!User.IsMyTurn || _gameEnded) return;
        NetProcess.SendBadukMove(-1, -1, isPass: true, User.CurrentRoomId);
    }

    private void OnAnalyzeClicked(object? sender, EventArgs e)
    {
        if (BoardView.IsShowingTerritory)
        {
            BoardView.ClearTerritoryOverlay();
            SituationBanner.IsVisible = false;
            return;
        }

        var s = BadukEngine.EstimateSituation(BoardView.GetBoardCopy(), _blackCaptures, _whiteCaptures);
        BoardView.SetTerritoryOverlay(s.TerritoryMap);

        string lead = s.LeadingTeam == eTeam.Black
            ? (User.Locale != "ko" ? $"Black +{Math.Abs(s.Diff):0.#}" : $"형세 판단: 흑 {Math.Abs(s.Diff):0.#}집 우세")
            : (User.Locale != "ko" ? $"White +{Math.Abs(s.Diff):0.#}" : $"형세 판단: 백 {Math.Abs(s.Diff):0.#}집 우세");

        SituationLeadLabel.Text = lead;
        SituationDetailLabel.Text = User.Locale != "ko"
            ? $"Black {s.BlackTotal:0.#} (T:{s.BlackTerritory} C:{s.BlackCaptures}) vs White {s.WhiteTotal:0.#} (T:{s.WhiteTerritory} C:{s.WhiteCaptures} +6.5)"
            : $"흑 {s.BlackTotal:0.#}집 (집 {s.BlackTerritory}+사석 {s.BlackCaptures})  vs  백 {s.WhiteTotal:0.#}집 (집 {s.WhiteTerritory}+사석 {s.WhiteCaptures}+덤 6.5)";
        SituationBanner.IsVisible = true;
    }

    private void OnPutStoneClicked(object? sender, EventArgs e) => TrySubmitStone();

    private void TrySubmitStone()
    {
        if (!User.IsMyTurn || _gameEnded) return;
        NetProcess.SendBadukMove(BoardView.AimX, BoardView.AimY, isPass: false, User.CurrentRoomId);
    }
}

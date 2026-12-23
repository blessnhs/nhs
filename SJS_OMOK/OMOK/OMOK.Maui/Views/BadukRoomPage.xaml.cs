using System.Diagnostics;
using OMOK.Baduk;
using OMOK.Navigation;
using OMOK.Network;
using OMOK.Popup;

namespace OMOK.Views;

public partial class BadukRoomPage : ContentPage
{
    private readonly Action<BadukRoomPage> _onHidden;
    private readonly Action _onClosed;
    private readonly BadukMatchClock _blackClock = new();
    private readonly BadukMatchClock _whiteClock = new();
    private readonly Stopwatch _turnElapsed = Stopwatch.StartNew();
    private readonly int _roomId;
    private eTeam _turn = eTeam.Black;
    private bool _isVisible;
    private bool _endRequested;
    private GAME_RESULT_NTY? _pendingResult;

    internal int RoomId => _roomId;
    private IDispatcherTimer? _turnTimer;
    private bool _isClosing = false;
    private bool _gameEnded = false;
    private bool _scored;
    private readonly List<BadukReplayMove> _moves = new();
    private int _blackCaptures = 0;
    private int _whiteCaptures = 0;

    public BadukRoomPage(Action<BadukRoomPage> onHidden, Action onClosed)
    {
        InitializeComponent();
        _onHidden = onHidden;
        _onClosed = onClosed;
        _roomId = User.CurrentRoomId;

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
            LeaveBtn.Text = "Lobby";
            ResignBtn.Text = "Resign";
            PassBtn.Text = "Pass";
            AnalyzeBtn.Text = "Analyze";
            PutBtn.Text = "Place";
        }

        UpdateBattleInfo();
        UpdateTurnHighlight(eTeam.Black);
        StartTurnTimer();
    }

    protected override async void OnAppearing()
    {
        base.OnAppearing();
        _isVisible = true;
        if (_pendingResult is { } result)
        {
            _pendingResult = null;
            await PopupNavigation.Instance.PushAsync(new GameResultPopup(result, _scored ? null : CloseRoom, showFinalBoard: _scored));
        }
    }

    protected override void OnDisappearing()
    {
        _isVisible = false;
        base.OnDisappearing();
    }

    private void StartTurnTimer()
    {
        _turnTimer = Dispatcher.CreateTimer();
        _turnTimer.Interval = TimeSpan.FromMilliseconds(200);
        _turnTimer.Tick += (_, _) => UpdateClock();
        _turnTimer.Start();
        UpdateClock();
    }

    private BadukMatchClock CurrentClock => _turn == eTeam.Black ? _blackClock : _whiteClock;

    private void UpdateClock()
    {
        if (_isClosing || _gameEnded)
            return;

        var (seconds, periods, overtime) = CurrentClock.Read(_turnElapsed.Elapsed.TotalSeconds);
        TimerLabel.Text = overtime ? $"{seconds}s ×{periods}" : $"{seconds / 60}:{seconds % 60:00}";
        TurnProgress.Progress = seconds / (double)(overtime ? BadukMatchClock.PeriodSeconds : BadukMatchClock.MainSeconds);

        if (periods == 0 && _turn == User.Color && !_endRequested && User.CurrentRoomId == _roomId && User.IsLogin)
        {
            RequestMatchEnd();
        }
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
        if (nty.VarRoomUser == null || nty.VarRoomUser.VarRoomNumber != _roomId || nty.VarRoomUser.VarIndex == User.Id)
            return;

        User.OppInfo.NickName = nty.VarRoomUser.VarName;
        User.OppInfo.PhotoPath = nty.VarRoomUser.PictureUri;
        UpdateBattleInfo();
    }

    private void OnBadukMove(BADUK_MOVE_RES res)
    {
        if (res.VarRoomNumber != _roomId || _gameEnded)
            return;

        if (res.VarCode != ErrorCode.Success)
        {
            DependencyService.Get<IMethodExt>()?.ShowToast("착수할 수 없는 자리입니다 (금수/패/자충수).");
            return;
        }

        eTeam stoneColor = res.VarColor == 0 ? eTeam.White : eTeam.Black;
        _moves.Add(new BadukReplayMove(res.VarX, res.VarY, res.VarPass));
        CurrentClock.FinishTurn(_turnElapsed.Elapsed.TotalSeconds);
        _turn = stoneColor == eTeam.Black ? eTeam.White : eTeam.Black;
        _turnElapsed.Restart();
        UpdateClock();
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

        if (_endRequested)
            return;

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
        if (nty.VarRoomNumber != _roomId)
            return;

        _scored = true;
        BoardView.ClearTerritoryOverlay();
        BoardView.SetDeadStones(nty.VarDeadPos);
        SituationLeadLabel.Text = User.Locale == "ko" ? "계가 완료" : "Final score";
        SituationDetailLabel.Text = User.Locale == "ko"
            ? $"흑 {nty.VarBlackScore:0.#}집 · 백 {nty.VarWhiteScore:0.#}집"
            : $"Black {nty.VarBlackScore:0.#} · White {nty.VarWhiteScore:0.#}";
        SituationBanner.IsVisible = true;
    }


    private async void OnGameResult(GAME_RESULT_NTY nty)
    {
        if (_gameEnded || (nty.VarIndex1 != User.Id && nty.VarIndex2 != User.Id))
            return;

        _gameEnded = true;
        ResignBtn.IsEnabled = false;
        User.IsMyTurn = false;

        bool iWon = nty.VarIndex == User.Id;
        if (iWon)
        {
            User.myInfo.win += 1;
            SQLite.InsertResultLog(DateTime.Now, $"[바둑] {User.OppInfo.NickName}", 1, _moves);
        }
        else
        {
            User.myInfo.lose += 1;
            SQLite.InsertResultLog(DateTime.Now, $"[바둑] {User.OppInfo.NickName}", 0, _moves);
        }

        User.NotifySessionUpdated();
        if (_isVisible)
            await PopupNavigation.Instance.PushAsync(new GameResultPopup(nty, _scored ? null : CloseRoom, showFinalBoard: _scored));
        else
            _pendingResult = nty;
    }

    private async void OnLeaveRoom(LEAVE_ROOM_RES res)
    {
        if (res.VarRoomNumber == _roomId && res.VarIndex == User.Id && !_isClosing && !_gameEnded && !_endRequested)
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
            if (!_endRequested)
                NetProcess.SendLeaveRoom(_roomId);
            User.state = PlayerState.Lobby;
            User.CurrentRoomId = 0;
        }

        _onClosed.Invoke();
        if (_isVisible)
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

        if (_isClosing || !_isVisible)
            return;

        _onHidden(this);
        await Navigation.PopModalAsync();
    }

    private async void OnResignClicked(object? sender, EventArgs e)
    {
        if (_isClosing || _gameEnded || _endRequested)
            return;

        bool korean = User.Locale == "ko";
        bool confirmed = await DisplayAlertAsync(
            korean ? "기권" : "Resign",
            korean ? "기권하면 이 대국은 패배로 기록됩니다." : "Resigning records this game as a loss.",
            korean ? "기권" : "Resign",
            korean ? "취소" : "Cancel");

        if (!confirmed || _isClosing || _gameEnded || _endRequested)
            return;

        RequestMatchEnd();
    }

    private void RequestMatchEnd()
    {
        _endRequested = true;
        User.IsMyTurn = false;
        ResignBtn.IsEnabled = false;
        TurnStatusLabel.Text = User.Locale == "ko" ? "대국 결과 확인 중" : "Waiting for result";
        NetProcess.SendLeaveRoom(_roomId);
    }


    private void OnLeftClicked(object? sender, EventArgs e) => BoardView.MoveAim(-1, 0);
    private void OnRightClicked(object? sender, EventArgs e) => BoardView.MoveAim(1, 0);
    private void OnUpClicked(object? sender, EventArgs e) => BoardView.MoveAim(0, -1);
    private void OnDownClicked(object? sender, EventArgs e) => BoardView.MoveAim(0, 1);

    private void OnPassClicked(object? sender, EventArgs e)
    {
        if (!User.IsMyTurn || _gameEnded || _endRequested || CurrentClock.Read(_turnElapsed.Elapsed.TotalSeconds).Periods == 0) return;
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
        if (!User.IsMyTurn || _gameEnded || _endRequested || CurrentClock.Read(_turnElapsed.Elapsed.TotalSeconds).Periods == 0) return;
        NetProcess.SendBadukMove(BoardView.AimX, BoardView.AimY, isPass: false, User.CurrentRoomId);
    }
}

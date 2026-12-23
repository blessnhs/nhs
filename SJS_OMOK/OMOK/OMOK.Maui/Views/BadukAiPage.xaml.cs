using OMOK.Baduk;
using OMOK.Navigation;
using OMOK.Popup;

namespace OMOK.Views;

public partial class BadukAiPage : ContentPage
{
    private readonly BadukEngine _engine = new();
    private readonly List<BadukReplayMove> _moves = new();
    private BadukAiDifficulty _difficulty = BadukAiDifficulty.Normal;
    private int _aiLevel = 0;
    private bool _isPlaying = false;
    private bool _aiThinking = false;

    public BadukAiPage()
    {
        InitializeComponent();

        _aiLevel = Math.Clamp(User.myInfo.level, 0, Helper.MaxLevel);
        _difficulty = Helper.GetAiDifficultyForLevel(_aiLevel);

        BoardContainer.SizeChanged += (_, _) =>
        {
            double s = Math.Min(BoardContainer.Width, BoardContainer.Height);
            if (s > 0)
            {
                BoardView.WidthRequest = s;
                BoardView.HeightRequest = s;
            }
        };

        BoardView.CellConfirmed += (_, _) => PlacePlayerStone();

        if (User.Locale != "ko")
        {
            LeaveBtn.Text = "Exit";
            StatusLabel.Text = "Baduk AI";
            ScoreBtn.Text = "Analyze";
            NewBtn.Text = "New";
            UndoBtn.Text = "Undo";
            NumBtn.Text = "Moves";
            PassBtn.Text = "Pass";
            PutBtn.Text = "Place";
        }
        UpdateDiffButtonText();

        StartNewGame();
    }

    private void UpdateDiffButtonText()
    {
        DiffBtn.Text = _difficulty switch
        {
            BadukAiDifficulty.Easy => User.Locale != "ko" ? "Easy" : "초급",
            BadukAiDifficulty.Hard => User.Locale != "ko" ? "Hard" : "고급",
            _ => User.Locale != "ko" ? "Normal" : "중급"
        };
    }

    private void StartNewGame()
    {
        _engine.Reset();
        _moves.Clear();
        BoardView.ClearBoard();
        BoardView.SetMoveNumbers(_engine.MoveNumbers);
        _isPlaying = true;
        _aiThinking = false;

        string myName = string.IsNullOrWhiteSpace(User.myInfo.NickName) ? "Player" : User.myInfo.NickName;
        BlackNameLabel.Text = $"{myName} ({Helper.LevelConverter(User.myInfo.level)})";
        WhiteNameLabel.Text = $"AlphaGo AI ({Helper.GetAiDisplayGrade(_aiLevel)})";
        RefreshInfo(-1, -1);
    }

    private void RefreshInfo(int lastX, int lastY)
    {
        BoardView.SyncFromBoard(_engine.Board, lastX, lastY, _engine.KoX, _engine.KoY);
        BoardView.SetMoveNumbers(_engine.MoveNumbers);
        SituationBanner.IsVisible = false;
        BlackCapLabel.Text = User.Locale != "ko" ? $"Captures: {_engine.BlackCaptures}" : $"사석: {_engine.BlackCaptures}";
        WhiteCapLabel.Text = User.Locale != "ko" ? $"Captures: {_engine.WhiteCaptures} (+6.5)" : $"사석: {_engine.WhiteCaptures} (덤 6.5)";
        BlackCard.Stroke = _engine.CurrentTurn == eTeam.Black ? Color.FromArgb("#F59E0B") : Color.FromArgb("#334155");
        WhiteCard.Stroke = _engine.CurrentTurn == eTeam.White ? Color.FromArgb("#F59E0B") : Color.FromArgb("#334155");
    }

    private async void StepAiTurn()
    {
        if (!_isPlaying || _aiThinking || _engine.CurrentTurn != eTeam.White)
            return;

        _aiThinking = true;
        await Task.Delay(200);
        if (!_isPlaying)
        {
            _aiThinking = false;
            return;
        }

        var (isPass, ax, ay) = await Task.Run(() => _engine.ChooseAiMove(eTeam.White, _difficulty, _aiLevel));
        if (isPass)
        {
            _engine.Pass(out bool bothPassed);
            _moves.Add(new BadukReplayMove(-1, -1, true));
            RefreshInfo(-1, -1);
            if (bothPassed)
                FinishGame();
            else
                DependencyService.Get<IMethodExt>()?.ShowToast("AI가 한수 쉬었습니다 (Pass).");
        }
        else
        {
            var status = _engine.TryPlace(ax, ay, eTeam.White, out _);
            if (status == BadukPlaceStatus.Ok)
            {
                _moves.Add(new BadukReplayMove(ax, ay, false));
                RefreshInfo(ax, ay);
            }
        }

        _aiThinking = false;
    }

    private async void FinishGame()
    {
        _isPlaying = false;
        var (blackScore, whiteScore, deadPositions) = _engine.ComputeScore();
        BoardView.ClearTerritoryOverlay();
        BoardView.SetDeadStones(deadPositions);
        SituationLeadLabel.Text = User.Locale == "ko" ? "계가 완료" : "Final score";
        SituationDetailLabel.Text = $"흑 {blackScore:0.#} · 백 {whiteScore:0.#}";
        SituationBanner.IsVisible = true;
        bool playerWins = blackScore > whiteScore;
        SQLite.InsertResultLog(DateTime.Now, "AlphaGo AI (바둑)", playerWins ? (byte)1 : (byte)0, _moves);

        await DisplayAlert(
            User.Locale != "ko" ? "Baduk Result" : "바둑 계가 결과",
            $"흑: {blackScore:0.#}집  vs  백: {whiteScore:0.#}집\n" +
            (playerWins ? (User.Locale != "ko" ? "You Win!" : "축하합니다! 승리했습니다.") : (User.Locale != "ko" ? "AI Wins!" : "AI가 승리했습니다.")),
            "OK");
    }

    private void OnScoreClicked(object? sender, EventArgs e)
    {
        if (BoardView.IsShowingTerritory)
        {
            BoardView.ClearTerritoryOverlay();
            SituationBanner.IsVisible = false;
            return;
        }

        var s = _engine.EstimateSituation();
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

    private async void OnNewGameClicked(object? sender, EventArgs e)
    {
        bool korean = User.Locale == "ko";
        string[] options = korean
            ? new[] { "호선 (덤 6.5)", "2점 접바둑", "3점 접바둑", "4점 접바둑", "6점 접바둑", "9점 접바둑" }
            : new[] { "Even (Komi 6.5)", "2-Stone Handicap", "3-Stone Handicap", "4-Stone Handicap", "6-Stone Handicap", "9-Stone Handicap" };

        string? choice = await DisplayActionSheetAsync(
            korean ? "새 대국 치수 선택" : "Select Handicap",
            korean ? "취소" : "Cancel",
            null,
            options);

        int idx = Array.IndexOf(options, choice);
        if (idx < 0)
            return;

        int handicap = idx switch { 1 => 2, 2 => 3, 3 => 4, 4 => 6, 5 => 9, _ => 0 };
        _engine.Reset(handicap);
        BoardView.ClearBoard();
        BoardView.SetMoveNumbers(_engine.MoveNumbers);
        _isPlaying = true;
        _aiThinking = false;
        RefreshInfo(-1, -1);
        if (handicap >= 2)
            StepAiTurn();
    }

    protected override bool OnBackButtonPressed()
    {
        OnLeaveClicked(this, EventArgs.Empty);
        return true;
    }

    private async void OnLeaveClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.PushAsync(new ConfirmPopup(async () =>
        {
            _isPlaying = false;
            await Navigation.PopModalAsync();
        }));
    }

    private void OnLeftClicked(object? sender, EventArgs e) => BoardView.MoveAim(-1, 0);
    private void OnRightClicked(object? sender, EventArgs e) => BoardView.MoveAim(1, 0);
    private void OnUpClicked(object? sender, EventArgs e) => BoardView.MoveAim(0, -1);
    private void OnDownClicked(object? sender, EventArgs e) => BoardView.MoveAim(0, 1);

    private void OnUndoClicked(object? sender, EventArgs e)
    {
        if (!_isPlaying || _aiThinking || !_engine.CanUndo)
            return;

        if (_engine.UndoLastRound(eTeam.Black))
        {
            int removed = Math.Min(2, _moves.Count);
            _moves.RemoveRange(_moves.Count - removed, removed);
            RefreshInfo(_engine.LastX, _engine.LastY);
        }
    }

    private void OnToggleNumbersClicked(object? sender, EventArgs e)
    {
        BoardView.ShowMoveNumbers = !BoardView.ShowMoveNumbers;
        NumBtn.TextColor = BoardView.ShowMoveNumbers ? Color.FromArgb("#F59E0B") : Color.FromArgb("#94A3B8");
    }

    private void OnDifficultyClicked(object? sender, EventArgs e)
    {
        _difficulty = _difficulty switch
        {
            BadukAiDifficulty.Easy => BadukAiDifficulty.Normal,
            BadukAiDifficulty.Normal => BadukAiDifficulty.Hard,
            _ => BadukAiDifficulty.Easy
        };

        _aiLevel = _difficulty switch
        {
            BadukAiDifficulty.Easy => 4,    // 15급
            BadukAiDifficulty.Hard => 21,   // 3단
            _ => 13                         // 6급
        };

        WhiteNameLabel.Text = $"AlphaGo AI ({Helper.GetAiDisplayGrade(_aiLevel)})";
        UpdateDiffButtonText();
    }

    private void OnPassClicked(object? sender, EventArgs e)
    {
        if (!_isPlaying || _aiThinking || _engine.CurrentTurn != eTeam.Black)
            return;

        _engine.Pass(out bool bothPassed);
        _moves.Add(new BadukReplayMove(-1, -1, true));
        RefreshInfo(-1, -1);
        if (bothPassed)
            FinishGame();
        else
            StepAiTurn();
    }

    private void OnPutStoneClicked(object? sender, EventArgs e) => PlacePlayerStone();

    private void PlacePlayerStone()
    {
        if (!_isPlaying || _aiThinking || _engine.CurrentTurn != eTeam.Black)
            return;

        int x = BoardView.AimX;
        int y = BoardView.AimY;
        var status = _engine.TryPlace(x, y, eTeam.Black, out _);
        if (status != BadukPlaceStatus.Ok)
        {
            string msg = status switch
            {
                BadukPlaceStatus.KoViolation => "패(Ko) 규칙으로 바로 둘 수 없습니다.",
                BadukPlaceStatus.Suicide => "자충수(착수 금지) 자리입니다.",
                _ => "이미 돌이 놓인 자리입니다."
            };
            DependencyService.Get<IMethodExt>()?.ShowToast(msg);
            return;
        }

        _moves.Add(new BadukReplayMove(x, y, false));
        RefreshInfo(x, y);
        StepAiTurn();
    }
}

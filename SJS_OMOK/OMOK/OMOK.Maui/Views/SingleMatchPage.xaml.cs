using OMOK.Navigation;
using OMOK.Popup;

namespace OMOK.Views;

public partial class SingleMatchPage : ContentPage
{
    private readonly AI _ai = new();
    private bool _isPlaying = false;

    public SingleMatchPage()
    {
        InitializeComponent();

        _ai._renderer = BoardView;
        _ai.TurnChanged += UpdateTurnHighlight;

        BoardContainer.SizeChanged += (_, _) =>
        {
            double s = Math.Min(BoardContainer.Width, BoardContainer.Height);
            if (s > 0)
            {
                BoardView.WidthRequest = s;
                BoardView.HeightRequest = s;
            }
        };

        BoardView.CellConfirmed += (_, _) => PlaceStoneAtAim();

        if (User.Locale != "ko")
        {
            LeaveBtn.Text = "Exit";
            RuleBtn.Text = "Rule";
            BeginBtn.Text = "New";
            PutBtn.Text = "Place";
            BlackTagLabel.Text = "Black (1st)";
            WhiteTagLabel.Text = "White (2nd)";
            StatusLabel.Text = "AI Match";
        }

        StartNewGame();
    }

    private void StartNewGame()
    {
        BoardView.ClearBoard();
        _ai.PlayGame(User.myInfo.ai_rule, User.myInfo.ai_mode);
        _isPlaying = true;
        UpdateBattleInfo();
        StepAiIfComputerTurn();
    }

    private void UpdateBattleInfo()
    {
        string rawName = string.IsNullOrWhiteSpace(User.myInfo.NickName) ? "Player" : User.myInfo.NickName;
        string myName = $"{rawName} ({Helper.LevelConverter(User.myInfo.level)})";
        string aiName = $"AlphaMok AI ({Helper.GetAiDisplayGrade(User.myInfo.level)})";
        if (User.Color == eTeam.Black)
        {
            BlackNameLabel.Text = myName;
            WhiteNameLabel.Text = aiName;
        }
        else
        {
            BlackNameLabel.Text = aiName;
            WhiteNameLabel.Text = myName;
        }
    }

    private void UpdateTurnHighlight(eTeam turnTeam)
    {
        var active = Color.FromArgb("#F59E0B");
        var normal = Color.FromArgb("#334155");
        BlackCard.Stroke = turnTeam == eTeam.Black ? active : normal;
        WhiteCard.Stroke = turnTeam == eTeam.White ? active : normal;
    }

    private async void StepAiIfComputerTurn()
    {
        if (!_isPlaying || !_ai.isComputer)
            return;

        await Task.Delay(180);
        if (!_isPlaying)
            return;

        _isPlaying = _ai.PlaygameLoop(this, User.myInfo.ai_mode);
    }

    private async void OnSettingClicked(object? sender, EventArgs e)
    {
        await PopupNavigation.Instance.PushAsync(new AIMenuPopup(StartNewGame));
    }

    private void OnRetryClicked(object? sender, EventArgs e)
    {
        StartNewGame();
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

    private void OnPutStoneClicked(object? sender, EventArgs e) => PlaceStoneAtAim();

    private void PlaceStoneAtAim()
    {
        if (!_isPlaying || _ai.isComputer)
            return;

        int x = BoardView.AimX;
        int y = BoardView.AimY;
        if (!BoardView.IsEmpty(x, y))
            return;

        _ai.aix = x;
        _ai.aiy = y;

        _isPlaying = _ai.PlaygameLoop(this, User.myInfo.ai_mode);
        if (_isPlaying && _ai.isComputer)
            StepAiIfComputerTurn();
    }
}

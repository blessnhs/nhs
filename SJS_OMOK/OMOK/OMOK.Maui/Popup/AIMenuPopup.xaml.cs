using OMOK.Navigation;

namespace OMOK.Popup;

public partial class AIMenuPopup : PopupPage
{
    private readonly Action _onStart;
    private int _rule = User.myInfo.ai_rule;
    private int _mode = User.myInfo.ai_mode;

    public AIMenuPopup(Action onStart)
    {
        InitializeComponent();
        _onStart = onStart;

        if (User.Locale != "ko")
        {
            TitleLabel.Text = "AI Match Settings";
            RuleLabel.Text = "Game Rule";
            RuleGomokuBtn.Text = "Gomoku";
            RuleNormalBtn.Text = "Normal";
            RuleRenjuBtn.Text = "Renju";
            TurnLabel.Text = "Your Stone";
            BlackFirstBtn.Text = "Black (1st)";
            WhiteFirstBtn.Text = "White (2nd)";
            StartBtn.Text = "Start Match";
        }
        RefreshSelection();
    }

    private void RefreshSelection()
    {
        var active = Color.FromArgb("#6366F1");
        var inactive = Color.FromArgb("#263349");

        RuleGomokuBtn.BackgroundColor = _rule == 1 ? active : inactive;
        RuleNormalBtn.BackgroundColor = _rule == 2 ? active : inactive;
        RuleRenjuBtn.BackgroundColor = _rule == 3 ? active : inactive;

        BlackFirstBtn.BackgroundColor = _mode == 2 ? active : inactive;
        WhiteFirstBtn.BackgroundColor = _mode == 1 ? active : inactive;
    }

    private void OnRuleClicked(object? sender, EventArgs e)
    {
        if (sender == RuleGomokuBtn) _rule = 1;
        else if (sender == RuleNormalBtn) _rule = 2;
        else if (sender == RuleRenjuBtn) _rule = 3;
        RefreshSelection();
    }

    private void OnTurnClicked(object? sender, EventArgs e)
    {
        _mode = sender == BlackFirstBtn ? 2 : 1;
        RefreshSelection();
    }

    private async void OnStartClicked(object? sender, EventArgs e)
    {
        User.myInfo.ai_rule = _rule;
        User.myInfo.ai_mode = _mode;
        User.myInfo.ai_reset_flag = true;
        await PopupNavigation.Instance.RemovePageAsync(this);
        _onStart.Invoke();
    }
}

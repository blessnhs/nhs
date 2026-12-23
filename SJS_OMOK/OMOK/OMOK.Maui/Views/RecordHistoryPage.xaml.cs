using Microsoft.Maui.Graphics;

namespace OMOK.Views;

public class HistoryItemViewModel
{
    public string ResultText { get; set; } = "";
    public Color ResultBg { get; set; } = Colors.Gray;
    public string OpponentName { get; set; } = "";
    public string TimeText { get; set; } = "";
    public string? BadukReplay { get; init; }
    public bool CanReplay => !string.IsNullOrWhiteSpace(BadukReplay);
    public string ReplayText => User.Locale == "ko" ? "돌려보기" : "Replay";
}

internal sealed class HistoryBarDrawable : IDrawable
{
    private readonly (string Label, int Win, int Loss)[] _bars;

    public HistoryBarDrawable((string Label, int Win, int Loss)[] bars)
    {
        _bars = bars;
    }

    public void Draw(ICanvas canvas, RectF dirtyRect)
    {
        float w = dirtyRect.Width;
        float h = dirtyRect.Height;
        if (w <= 0 || h <= 0) return;

        int maxVal = Math.Max(1, _bars.Max(b => Math.Max(b.Win, b.Loss)));
        float bottomPad = 24f;
        float topPad = 18f;
        float chartH = h - bottomPad - topPad;
        float groupW = w / _bars.Length;
        float barW = Math.Min(22f, groupW * 0.28f);

        for (int i = 0; i < _bars.Length; i++)
        {
            float cx = groupW * i + groupW * 0.5f;
            float winH = (_bars[i].Win / (float)maxVal) * chartH;
            float lossH = (_bars[i].Loss / (float)maxVal) * chartH;

            canvas.FillColor = Color.FromArgb("#10B981");
            canvas.FillRoundedRectangle(cx - barW - 2, topPad + chartH - winH, barW, Math.Max(2f, winH), 4);

            canvas.FillColor = Color.FromArgb("#F43F5E");
            canvas.FillRoundedRectangle(cx + 2, topPad + chartH - lossH, barW, Math.Max(2f, lossH), 4);

            canvas.FontColor = Color.FromArgb("#94A3B8");
            canvas.FontSize = 11;
            canvas.DrawString(_bars[i].Label, cx - groupW * 0.45f, h - bottomPad + 4, groupW * 0.9f, 18, HorizontalAlignment.Center, VerticalAlignment.Top);

            canvas.FontColor = Color.FromArgb("#F8FAFC");
            canvas.FontSize = 10;
            canvas.DrawString($"{_bars[i].Win}/{_bars[i].Loss}", cx - groupW * 0.45f, 0, groupW * 0.9f, 16, HorizontalAlignment.Center, VerticalAlignment.Top);
        }
    }
}

public partial class RecordHistoryPage : ContentPage
{
    public RecordHistoryPage()
    {
        InitializeComponent();

        if (User.Locale != "ko")
        {
            TitleLabel.Text = "📊 Match History & Stats";
            TotalCaption.Text = "Total";
            WinLossCaption.Text = "Win / Loss";
            WinRateCaption.Text = "Win Rate";
            ChartTitle.Text = "Win / Loss (Year · Month · Week · Today)";
            ListTitle.Text = "Recent Matches";
            EmptyLabel.Text = "No match history saved yet.";
        }

        LoadHistory();
    }

    private void LoadHistory()
    {
        var list = SQLite.ReadResultLog();
        var now = DateTime.Now;
        var today = now.Date;
        int diffToMonday = ((int)today.DayOfWeek - (int)DayOfWeek.Monday + 7) % 7;
        var weekStart = today.AddDays(-diffToMonday);

        int yW = 0, yL = 0, mW = 0, mL = 0, wW = 0, wL = 0, dW = 0, dL = 0;
        int totalW = 0, totalL = 0;

        var items = new List<HistoryItemViewModel>();
        foreach (var r in list)
        {
            bool win = r.Result == 1;
            if (win) totalW++; else totalL++;

            if (r.Time.Year == now.Year)
            {
                if (win) yW++; else yL++;
                if (r.Time.Month == now.Month)
                {
                    if (win) mW++; else mL++;
                }
            }
            if (r.Time.Date >= weekStart && r.Time.Date <= today)
            {
                if (win) wW++; else wL++;
            }
            if (r.Time.Date == today)
            {
                if (win) dW++; else dL++;
            }

            items.Add(new HistoryItemViewModel
            {
                ResultText = win ? (User.Locale != "ko" ? "WIN" : "승리") : (User.Locale != "ko" ? "LOSS" : "패배"),
                ResultBg = win ? Color.FromArgb("#10B981") : Color.FromArgb("#F43F5E"),
                OpponentName = string.IsNullOrWhiteSpace(r.OpponentName) ? "Opponent" : r.OpponentName,
                TimeText = r.Time.ToString("MM/dd HH:mm"),
                BadukReplay = r.BadukReplay
            });
        }

        int total = totalW + totalL;
        TotalGamesLabel.Text = total.ToString();
        WinLossLabel.Text = $"{totalW} / {totalL}";
        WinRateLabel.Text = total > 0 ? $"{(totalW * 100 / total)}%" : "0%";

        var bars = User.Locale != "ko"
            ? new[] { ("Year", yW, yL), ("Month", mW, mL), ("Week", wW, wL), ("Today", dW, dL) }
            : new[] { ("올해", yW, yL), ("이번달", mW, mL), ("이번주", wW, wL), ("오늘", dW, dL) };
        StatsChartView.Drawable = new HistoryBarDrawable(bars);
        HistoryListView.ItemsSource = items;
    }

    private async void OnReplayClicked(object? sender, EventArgs e)
    {
        if (sender is not Button { BindingContext: HistoryItemViewModel { BadukReplay: { } replay } item })
            return;

        Baduk.BadukReplayMove[]? moves;
        try
        {
            moves = System.Text.Json.JsonSerializer.Deserialize<Baduk.BadukReplayMove[]>(replay);
        }
        catch (System.Text.Json.JsonException)
        {
            moves = null;
        }

        if (moves is not { Length: > 0 })
        {
            await DisplayAlertAsync(User.Locale == "ko" ? "기보" : "Replay",
                User.Locale == "ko" ? "이 기보를 읽을 수 없습니다." : "This game record cannot be read.", "OK");
            return;
        }

        await Navigation.PushModalAsync(new BadukViewerPage(item.OpponentName, moves));
    }

    private async void OnBackClicked(object? sender, EventArgs e)
    {
        await Navigation.PopModalAsync();
    }
}

using Microsoft.Maui.Controls.Shapes;
using Microsoft.Maui.Graphics;
using OMOK.Baduk;
using OMOK.Controls;
using OMOK.Network;

namespace OMOK.Views;

internal sealed class BadukViewerPage : ContentPage
{
    private const int BoardSize = BadukEngine.Size;
    private readonly BadukBoardView _board = new() { InputTransparent = true };
    private readonly Label _status = new() { HorizontalTextAlignment = TextAlignment.Center, FontSize = 13, FontAttributes = FontAttributes.Bold, TextColor = Color.FromArgb("#E2E8F0") };
    private readonly ScoreChartDrawable _chartDrawable = new();
    private readonly GraphicsView _chartView;
    private readonly int _roomId;
    private readonly IReadOnlyList<BadukReplayMove>? _moves;
    private readonly List<double> _diffHistory = new();
    private readonly Slider _slider = new() { Minimum = 0, Maximum = 1, IsVisible = false };
    private readonly Button _previous;
    private readonly Button _next;
    private readonly Button _variationBtn;
    private readonly HorizontalStackLayout _controls;
    private IDispatcherTimer? _poll;
    private BadukEngine? _variationEngine;
    private int _ply;
    private bool _finished;
    private bool _inVariation;
    private bool _suppressSlider;

    internal BadukViewerPage(int roomId, string name) : this(name)
    {
        _roomId = roomId;
        _status.Text = User.Locale == "ko" ? "관전 연결 중…" : "Connecting to the match…";
    }

    internal BadukViewerPage(string name, IReadOnlyList<BadukReplayMove> moves) : this(name)
    {
        _moves = moves;
        _controls.IsVisible = true;
        _slider.IsVisible = moves.Count > 0;
        _slider.Maximum = Math.Max(1, moves.Count);
        _variationBtn.IsVisible = true;

        BuildReplayDiffHistory(moves);
        ShowMove(0);
    }

    private BadukViewerPage(string name)
    {
        BackgroundColor = Color.FromArgb("#0B1120");
        bool korean = User.Locale == "ko";
        var close = new Button
        {
            Text = korean ? "닫기" : "Close",
            HorizontalOptions = LayoutOptions.Start,
            CornerRadius = 10,
            BackgroundColor = Color.FromArgb("#1E293B"),
            TextColor = Color.FromArgb("#E2E8F0"),
            HeightRequest = 36,
            Padding = new Thickness(12, 0)
        };
        close.Clicked += async (_, _) => await Navigation.PopModalAsync();
        var heading = new Label { Text = name, FontSize = 17, FontAttributes = FontAttributes.Bold, TextColor = Color.FromArgb("#F8FAFC"), VerticalOptions = LayoutOptions.Center };

        _variationBtn = new Button
        {
            Text = korean ? "참고도" : "Explore",
            IsVisible = false,
            CornerRadius = 10,
            BackgroundColor = Color.FromArgb("#1E293B"),
            TextColor = Color.FromArgb("#38BDF8"),
            HeightRequest = 36,
            Padding = new Thickness(12, 0)
        };
        _variationBtn.Clicked += (_, _) => ToggleVariation();

        var header = new Grid
        {
            ColumnSpacing = 10,
            ColumnDefinitions = { new(GridLength.Auto), new(GridLength.Star), new(GridLength.Auto) }
        };
        header.Add(close, 0, 0);
        header.Add(heading, 1, 0);
        header.Add(_variationBtn, 2, 0);

        _chartView = new GraphicsView { Drawable = _chartDrawable, HeightRequest = 56 };
        var chartBorder = new Border
        {
            BackgroundColor = Color.FromArgb("#162235"),
            Stroke = Color.FromArgb("#2A3B55"),
            StrokeThickness = 1,
            StrokeShape = new RoundRectangle { CornerRadius = 10 },
            Padding = new Thickness(8, 4),
            Content = _chartView
        };

        _previous = new Button { Text = korean ? "이전 수" : "Prev", CornerRadius = 10, BackgroundColor = Color.FromArgb("#1E293B"), TextColor = Colors.White };
        _next = new Button { Text = korean ? "다음 수" : "Next", CornerRadius = 10, BackgroundColor = Color.FromArgb("#4F46E5"), TextColor = Colors.White };
        var first = new Button { Text = korean ? "처음" : "First", CornerRadius = 10, BackgroundColor = Color.FromArgb("#1E293B"), TextColor = Colors.White };
        var last = new Button { Text = korean ? "마지막" : "Last", CornerRadius = 10, BackgroundColor = Color.FromArgb("#1E293B"), TextColor = Colors.White };
        _previous.Clicked += (_, _) => ShowMove(_ply - 1);
        _next.Clicked += (_, _) => ShowMove(_ply + 1);
        first.Clicked += (_, _) => ShowMove(0);
        last.Clicked += (_, _) => ShowMove(_moves?.Count ?? 0);
        _controls = new HorizontalStackLayout
        {
            IsVisible = false,
            HorizontalOptions = LayoutOptions.Center,
            Spacing = 6,
            Children = { first, _previous, _next, last }
        };

        _slider.ValueChanged += (_, e) =>
        {
            if (_suppressSlider || _moves == null)
                return;
            int target = (int)Math.Round(e.NewValue);
            if (target != _ply)
                ShowMove(target);
        };

        _board.CellConfirmed += OnVariationCellConfirmed;

        var frame = new Grid { HorizontalOptions = LayoutOptions.Fill, VerticalOptions = LayoutOptions.Fill };
        _board.HorizontalOptions = LayoutOptions.Center;
        _board.VerticalOptions = LayoutOptions.Center;
        frame.Children.Add(_board);
        frame.SizeChanged += (_, _) =>
        {
            double size = Math.Min(frame.Width, frame.Height);
            if (size > 0)
                _board.WidthRequest = _board.HeightRequest = size;
        };

        var layout = new Grid
        {
            Padding = 12,
            RowSpacing = 8,
            RowDefinitions =
            {
                new(GridLength.Auto),
                new(GridLength.Auto),
                new(GridLength.Star),
                new(GridLength.Auto),
                new(GridLength.Auto),
                new(GridLength.Auto)
            }
        };
        layout.Add(header, 0, 0);
        layout.Add(chartBorder, 0, 1);
        layout.Add(frame, 0, 2);
        layout.Add(_status, 0, 3);
        layout.Add(_slider, 0, 4);
        layout.Add(_controls, 0, 5);
        Content = layout;
    }

    private void BuildReplayDiffHistory(IReadOnlyList<BadukReplayMove> moves)
    {
        _diffHistory.Clear();
        var game = new BadukEngine();
        _diffHistory.Add(-BadukEngine.Komi);
        foreach (var m in moves)
        {
            if (m.IsPass)
                game.Pass(out _);
            else
                game.TryPlace(m.X, m.Y, game.CurrentTurn, out _);

            _diffHistory.Add(game.EstimateSituation().Diff);
        }
        _chartDrawable.SetData(_diffHistory, 0);
        _chartView.Invalidate();
    }

    private void ToggleVariation()
    {
        if (_moves == null)
            return;

        bool korean = User.Locale == "ko";
        _inVariation = !_inVariation;
        if (_inVariation)
        {
            _variationEngine = BuildEngineAt(_ply);
            _board.InputTransparent = false;
            _variationBtn.Text = korean ? "기보로 복귀" : "Back to Record";
            _variationBtn.BackgroundColor = Color.FromArgb("#0F766E");
            _status.Text = korean ? $"참고도 놓아보기 (기준: {_ply}수)" : $"Variation mode (from move {_ply})";
        }
        else
        {
            _variationEngine = null;
            _board.InputTransparent = true;
            _variationBtn.Text = korean ? "참고도" : "Explore";
            _variationBtn.BackgroundColor = Color.FromArgb("#1E293B");
            ShowMove(_ply);
        }
    }

    private void OnVariationCellConfirmed(int x, int y)
    {
        if (!_inVariation || _variationEngine == null)
            return;

        if (_variationEngine.TryPlace(x, y, _variationEngine.CurrentTurn, out var captured) != BadukPlaceStatus.Ok)
            return;

        if (captured.Count > 0) BadukAudio.PlayCapture();
        else BadukAudio.PlayStone();

        _board.SyncFromBoard(_variationEngine.Board, _variationEngine.LastX, _variationEngine.LastY, _variationEngine.KoX, _variationEngine.KoY);
        _board.SetMoveNumbers(_variationEngine.MoveNumbers);
        _board.ShowMoveNumbers = true;
    }

    private BadukEngine BuildEngineAt(int step)
    {
        var game = new BadukEngine();
        if (_moves == null)
            return game;

        for (int i = 0; i < step && i < _moves.Count; i++)
        {
            var move = _moves[i];
            if (move.IsPass)
                game.Pass(out _);
            else
                game.TryPlace(move.X, move.Y, game.CurrentTurn, out _);
        }
        return game;
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        if (_roomId <= 0 || _finished || _poll != null)
            return;

        NetProcess.RoomListReceived += OnSpectatorBoard;
        _poll = Dispatcher.CreateTimer();
        _poll.Interval = TimeSpan.FromSeconds(1);
        _poll.Tick += Poll;
        _poll.Start();
        Poll(this, EventArgs.Empty);
    }

    protected override void OnDisappearing()
    {
        StopWatching();
        base.OnDisappearing();
    }

    private void Poll(object? sender, EventArgs args) => NetProcess.RequestBadukSpectatorBoard(_roomId);

    private void StopWatching()
    {
        NetProcess.RoomListReceived -= OnSpectatorBoard;
        if (_poll == null)
            return;
        _poll.Stop();
        _poll.Tick -= Poll;
        _poll = null;
    }

    private void OnSpectatorBoard(ROOM_LIST_RES response)
    {
        if (!response.HasWatchedBadukRoom || response.WatchedBadukRoom != _roomId)
            return;

        bool korean = User.Locale == "ko";
        if (response.VarCode != ErrorCode.Success || response.BadukBoard.Length != BoardSize * BoardSize)
        {
            _status.Text = korean ? "관전할 수 없는 대국입니다." : "This match is unavailable.";
            _finished = true;
            StopWatching();
            return;
        }

        var position = new eTeam[BoardSize, BoardSize];
        for (int y = 0; y < BoardSize; y++)
            for (int x = 0; x < BoardSize; x++)
                position[y, x] = response.BadukBoard[y * BoardSize + x] switch
                {
                    1 => eTeam.Black,
                    2 => eTeam.White,
                    _ => eTeam.None
                };

        _board.SyncFromBoard(position);
        var sit = BadukEngine.EstimateSituation(position, response.BadukBlackCaptures, response.BadukWhiteCaptures);
        _diffHistory.Add(sit.Diff);
        _chartDrawable.SetData(_diffHistory, _diffHistory.Count - 1);
        _chartView.Invalidate();

        string state = response.BadukEnded ? (korean ? "대국 종료" : "Finished") : (korean ? "관전 중" : "Watching");
        string lead = sit.Diff >= 0 ? (korean ? $"흑 +{sit.Diff:0.#}" : $"B +{sit.Diff:0.#}") : (korean ? $"백 +{-sit.Diff:0.#}" : $"W +{-sit.Diff:0.#}");
        _status.Text = $"{state} · {(korean ? "사석" : "Cap")} {response.BadukBlackCaptures}/{response.BadukWhiteCaptures} · {lead}";
        if (response.BadukEnded)
        {
            _finished = true;
            StopWatching();
        }
    }

    private void ShowMove(int step)
    {
        if (_moves == null || step < 0 || step > _moves.Count)
            return;

        if (_inVariation)
            ToggleVariation();

        var game = BuildEngineAt(step);
        _ply = step;
        _suppressSlider = true;
        _slider.Value = step;
        _suppressSlider = false;

        _board.SyncFromBoard(game.Board, game.LastX, game.LastY, game.KoX, game.KoY);
        _board.SetMoveNumbers(game.MoveNumbers);
        _board.ShowMoveNumbers = true;

        _chartDrawable.SetData(_diffHistory, step);
        _chartView.Invalidate();

        string pass = step > 0 && _moves[step - 1].IsPass ? (User.Locale == "ko" ? " · 한 수 쉼" : " · Pass") : "";
        string diffText = step < _diffHistory.Count
            ? (_diffHistory[step] >= 0 ? $" · 흑 +{_diffHistory[step]:0.#}집" : $" · 백 +{-_diffHistory[step]:0.#}집")
            : "";
        _status.Text = $"{step} / {_moves.Count}{pass}{diffText}";
        _previous.IsEnabled = step > 0;
        _next.IsEnabled = step < _moves.Count;
    }

    private sealed class ScoreChartDrawable : IDrawable
    {
        private IReadOnlyList<double> _diffs = Array.Empty<double>();
        private int _currentIndex;

        internal void SetData(IReadOnlyList<double> diffs, int currentIndex)
        {
            _diffs = diffs;
            _currentIndex = currentIndex;
        }

        public void Draw(ICanvas canvas, RectF rect)
        {
            float w = rect.Width;
            float h = rect.Height;
            if (w <= 0 || h <= 0)
                return;

            float midY = h * 0.5f;
            canvas.StrokeColor = Color.FromArgb("#334155");
            canvas.StrokeSize = 1f;
            canvas.DrawLine(0, midY, w, midY);

            canvas.FontColor = Color.FromArgb("#94A3B8");
            canvas.FontSize = 9f;
            canvas.DrawString("흑", 2, 2, 20, 14, HorizontalAlignment.Left, VerticalAlignment.Top);
            canvas.DrawString("백", 2, h - 16, 20, 14, HorizontalAlignment.Left, VerticalAlignment.Bottom);

            if (_diffs.Count < 2)
                return;

            double maxAbs = 15.0;
            foreach (double d in _diffs)
                maxAbs = Math.Max(maxAbs, Math.Abs(d));

            float dx = w / Math.Max(1, _diffs.Count - 1);
            var path = new PathF();
            for (int i = 0; i < _diffs.Count; i++)
            {
                float x = i * dx;
                float norm = (float)Math.Clamp(_diffs[i] / maxAbs, -1.0, 1.0);
                float y = midY - norm * (midY - 5f);
                if (i == 0) path.MoveTo(x, y);
                else path.LineTo(x, y);
            }

            canvas.StrokeColor = Color.FromArgb("#38BDF8");
            canvas.StrokeSize = 2f;
            canvas.DrawPath(path);

            int idx = Math.Clamp(_currentIndex, 0, _diffs.Count - 1);
            float cx = idx * dx;
            float cNorm = (float)Math.Clamp(_diffs[idx] / maxAbs, -1.0, 1.0);
            float cy = midY - cNorm * (midY - 5f);
            canvas.FillColor = _diffs[idx] >= 0 ? Color.FromArgb("#F59E0B") : Color.FromArgb("#F8FAFC");
            canvas.FillCircle(cx, cy, 4.5f);
        }
    }
}

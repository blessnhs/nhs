using Microsoft.Maui.Controls.Shapes;
using Microsoft.Maui.Graphics;
using OMOK.Baduk;

namespace OMOK.Views;

internal sealed class BadukPuzzlePage : ContentPage
{
    private readonly ShortsBoard _board = new();
    private readonly Label _counterLabel = new() { FontSize = 13, FontAttributes = FontAttributes.Bold, TextColor = Color.FromArgb("#F8FAFC") };
    private readonly Label _streakLabel = new() { FontSize = 11, FontAttributes = FontAttributes.Bold, TextColor = Color.FromArgb("#FBBF24") };
    private readonly Border _solvedBadge;
    private readonly Label _solvedBadgeLabel = new() { FontSize = 11, FontAttributes = FontAttributes.Bold, TextColor = Color.FromArgb("#D1FAE5") };
    private readonly Label _titleLabel = new() { FontSize = 20, FontAttributes = FontAttributes.Bold, TextColor = Color.FromArgb("#F8FAFC"), HorizontalTextAlignment = TextAlignment.Center };
    private readonly Label _goalLabel = new() { FontSize = 14, FontAttributes = FontAttributes.Bold, TextColor = Color.FromArgb("#F59E0B"), VerticalOptions = LayoutOptions.Center };
    private readonly Border _feedbackBanner;
    private readonly Label _feedbackLabel = new() { FontSize = 13, FontAttributes = FontAttributes.Bold, TextColor = Color.FromArgb("#E2E8F0"), HorizontalTextAlignment = TextAlignment.Center };
    private readonly Button _prevBtn;
    private readonly Button _nextBtn;
    private readonly Random _rng = new();

    private BadukPuzzleEntry _puzzle = null!;
    private IReadOnlyList<PuzzleBranch> _branches = Array.Empty<PuzzleBranch>();
    private BadukEngine _engine = new();
    private int _stage = 1;
    private int _attempt = 0;
    private int _streak = 0;
    private bool _waiting = false;
    private bool _solved = false;

    private static bool Korean => User.Locale == "ko";

    internal BadukPuzzlePage()
    {
        _streak = Preferences.Default.Get("BadukShorts.Streak", 0);
        Background = new LinearGradientBrush
        {
            StartPoint = new Point(0, 0),
            EndPoint = new Point(0, 1),
            GradientStops =
            {
                new GradientStop(Color.FromArgb("#0B1120"), 0f),
                new GradientStop(Color.FromArgb("#111827"), 1f)
            }
        };

        var closeBtn = new Button
        {
            Text = Korean ? "✕ 닫기" : "✕ Close",
            FontSize = 12,
            CornerRadius = 12,
            BackgroundColor = Color.FromArgb("#1E293B"),
            TextColor = Color.FromArgb("#E2E8F0"),
            HeightRequest = 36,
            Padding = new Thickness(12, 0)
        };
        closeBtn.Clicked += async (_, _) => await Navigation.PopModalAsync();

        _solvedBadgeLabel.Text = Korean ? "✓ 해결" : "✓ Solved";
        _solvedBadge = new Border
        {
            BackgroundColor = Color.FromArgb("#065F46"),
            StrokeThickness = 0,
            StrokeShape = new RoundRectangle { CornerRadius = 8 },
            Padding = new Thickness(8, 2),
            IsVisible = false,
            Content = _solvedBadgeLabel
        };

        var counterPill = new Border
        {
            BackgroundColor = Color.FromArgb("#162235"),
            Stroke = Color.FromArgb("#2A3B55"),
            StrokeThickness = 1,
            StrokeShape = new RoundRectangle { CornerRadius = 12 },
            Padding = new Thickness(10, 5),
            HorizontalOptions = LayoutOptions.Center,
            VerticalOptions = LayoutOptions.Center,
            Content = new HorizontalStackLayout
            {
                Spacing = 6,
                VerticalOptions = LayoutOptions.Center,
                Children = { _counterLabel, _streakLabel, _solvedBadge }
            }
        };

        var dailyBtn = new Button
        {
            Text = Korean ? "⭐ 오늘" : "⭐ Daily",
            FontSize = 12,
            CornerRadius = 12,
            BackgroundColor = Color.FromArgb("#1E293B"),
            TextColor = Color.FromArgb("#FBBF24"),
            HeightRequest = 36,
            Padding = new Thickness(10, 0)
        };
        dailyBtn.Clicked += (_, _) =>
        {
            int daySeed = DateTime.Today.Year * 1000 + DateTime.Today.DayOfYear;
            int dailyStage = (daySeed % BadukPuzzleCatalog.Count) + 1;
            LoadStage(dailyStage);
        };

        var topBar = new Grid
        {
            ColumnSpacing = 8,
            ColumnDefinitions = { new(GridLength.Auto), new(GridLength.Star), new(GridLength.Auto) }
        };
        topBar.Add(closeBtn, 0, 0);
        topBar.Add(counterPill, 1, 0);
        topBar.Add(dailyBtn, 2, 0);

        // BadukMaestro Shorts-style hook header
        var goalRow = new HorizontalStackLayout
        {
            Spacing = 8,
            HorizontalOptions = LayoutOptions.Center,
            Children =
            {
                new Image { Source = "black_stone.png", WidthRequest = 20, HeightRequest = 20, VerticalOptions = LayoutOptions.Center },
                _goalLabel
            }
        };

        var hookHeader = new VerticalStackLayout
        {
            Spacing = 4,
            Children = { _titleLabel, goalRow }
        };

        // Board container with shadow & vertical swipe (YouTube Shorts feel)
        var boardWrapper = new Grid
        {
            VerticalOptions = LayoutOptions.Center,
            HorizontalOptions = LayoutOptions.Center,
            Shadow = new Shadow { Brush = Brush.Black, Offset = new Point(0, 8), Radius = 20, Opacity = 0.55f }
        };
        boardWrapper.Add(_board);
        boardWrapper.SizeChanged += (_, _) =>
        {
            double s = Math.Min(boardWrapper.Width, boardWrapper.Height);
            if (s > 0)
            {
                _board.WidthRequest = s;
                _board.HeightRequest = s;
            }
        };

        var swipeUp = new SwipeGestureRecognizer { Direction = SwipeDirection.Up };
        swipeUp.Swiped += (_, _) => LoadStage(_stage >= BadukPuzzleCatalog.Count ? 1 : _stage + 1);
        var swipeDown = new SwipeGestureRecognizer { Direction = SwipeDirection.Down };
        swipeDown.Swiped += (_, _) => LoadStage(_stage <= 1 ? BadukPuzzleCatalog.Count : _stage - 1);
        boardWrapper.GestureRecognizers.Add(swipeUp);
        boardWrapper.GestureRecognizers.Add(swipeDown);

        _board.MoveSelected += TryMove;

        _feedbackBanner = new Border
        {
            BackgroundColor = Color.FromArgb("#162235"),
            Stroke = Color.FromArgb("#334155"),
            StrokeThickness = 1,
            StrokeShape = new RoundRectangle { CornerRadius = 12 },
            Padding = new Thickness(12, 8),
            Content = _feedbackLabel
        };

        _prevBtn = MakeActionBtn(Korean ? "◀ 이전" : "◀ Prev", "#1E293B", "#E2E8F0");
        var retryBtn = MakeActionBtn(Korean ? "↺ 다시" : "↺ Retry", "#1E293B", "#E2E8F0");
        var hintBtn = MakeActionBtn(Korean ? "💡 힌트" : "💡 Hint", "#1E293B", "#F59E0B");
        var answerBtn = MakeActionBtn(Korean ? "▶ 정답" : "▶ Solve", "#0F766E", "#FFFFFF");
        _nextBtn = MakeActionBtn(Korean ? "다음 ▶" : "Next ▶", "#4F46E5", "#FFFFFF");

        _prevBtn.Clicked += (_, _) => LoadStage(_stage <= 1 ? BadukPuzzleCatalog.Count : _stage - 1);
        retryBtn.Clicked += (_, _) => LoadStage(_stage);
        hintBtn.Clicked += (_, _) => ShowHint();
        answerBtn.Clicked += async (_, _) => await PlaySolutionAsync();
        _nextBtn.Clicked += (_, _) => LoadStage(_stage >= BadukPuzzleCatalog.Count ? 1 : _stage + 1);

        var bottomBar = new Grid
        {
            ColumnSpacing = 6,
            ColumnDefinitions =
            {
                new(GridLength.Star), new(GridLength.Star), new(GridLength.Star), new(GridLength.Star), new(GridLength.Star)
            }
        };
        bottomBar.Add(_prevBtn, 0, 0);
        bottomBar.Add(retryBtn, 1, 0);
        bottomBar.Add(hintBtn, 2, 0);
        bottomBar.Add(answerBtn, 3, 0);
        bottomBar.Add(_nextBtn, 4, 0);

        var layout = new Grid
        {
            Padding = new Thickness(14, 16, 14, 16),
            RowSpacing = 10,
            RowDefinitions =
            {
                new(GridLength.Auto),
                new(GridLength.Auto),
                new(GridLength.Star),
                new(GridLength.Auto),
                new(GridLength.Auto)
            }
        };
        layout.Add(topBar, 0, 0);
        layout.Add(hookHeader, 0, 1);
        layout.Add(boardWrapper, 0, 2);
        layout.Add(_feedbackBanner, 0, 3);
        layout.Add(bottomBar, 0, 4);

        Content = layout;

        int lastStage = Math.Clamp(Preferences.Default.Get("BadukShorts.LastStage", 1), 1, BadukPuzzleCatalog.Count);
        LoadStage(lastStage);
    }

    private static Button MakeActionBtn(string text, string bgHex, string fgHex) => new()
    {
        Text = text,
        FontSize = 12,
        FontAttributes = FontAttributes.Bold,
        CornerRadius = 12,
        BackgroundColor = Color.FromArgb(bgHex),
        TextColor = Color.FromArgb(fgHex),
        HeightRequest = 44,
        Padding = new Thickness(4, 0)
    };

    private void LoadStage(int stage)
    {
        if (stage < 1 || stage > BadukPuzzleCatalog.Count)
            return;

        _attempt++;
        _waiting = false;
        _solved = false;
        _stage = stage;
        Preferences.Default.Set("BadukShorts.LastStage", stage);

        _puzzle = BadukPuzzleCatalog.Get(stage);
        _branches = _puzzle.Branches;
        _engine = BadukPuzzleCatalog.CreatePosition(_puzzle);

        _counterLabel.Text = $"#{stage:00} / {BadukPuzzleCatalog.Count}";
        _streakLabel.Text = _streak > 0 ? $"🔥{_streak}" : "";
        _streakLabel.IsVisible = _streak > 0;
        _solvedBadge.IsVisible = BadukPuzzleProgress.IsSolved(_puzzle.Id);
        _titleLabel.Text = Korean ? _puzzle.TitleKo : _puzzle.TitleEn;
        _goalLabel.Text = Korean ? _puzzle.GoalKo : _puzzle.GoalEn;

        SetFeedback(Korean ? "착수할 자리를 터치하세요 (위·아래 스와이프로 문제 이동)" : "Tap to play (swipe up/down for next/prev)", "#334155", "#CBD5E1");
        _board.SetHint(-1, -1);
        _board.SetWrong(-1, -1);
        _board.Update(_engine, -1, -1);
    }

    private void SetFeedback(string text, string strokeHex, string textHex)
    {
        _feedbackLabel.Text = text;
        _feedbackLabel.TextColor = Color.FromArgb(textHex);
        _feedbackBanner.Stroke = Color.FromArgb(strokeHex);
    }

    private void ShowHint()
    {
        if (_waiting || _solved || _branches.Count == 0)
            return;

        var first = _branches[0];
        _board.SetHint(first.X, first.Y);
        SetFeedback(Korean ? "💡 노란 원이 표시된 급소를 확인해 보세요!" : "💡 Check the highlighted vital point!", "#F59E0B", "#FEF3C7");
    }

    private async Task PlaySolutionAsync()
    {
        if (_waiting)
            return;

        int attempt = ++_attempt;
        _waiting = true;
        _solved = false;
        _engine = BadukPuzzleCatalog.CreatePosition(_puzzle);
        _board.SetHint(-1, -1);
        _board.SetWrong(-1, -1);
        _board.Update(_engine, -1, -1);
        SetFeedback(Korean ? "▶ 정답 수순을 재생합니다..." : "▶ Playing solution sequence...", "#0F766E", "#A7F3D0");

        int lastVx = -1, lastVy = -1;
        foreach (var step in _puzzle.Solution)
        {
            await Task.Delay(550);
            if (attempt != _attempt)
                return;

            var (bx, by) = BadukPuzzleCatalog.ToBoard(step.X, step.Y);
            if (_engine.TryPlace(bx, by, step.Team, out var cap) == BadukPlaceStatus.Ok)
            {
                if (cap.Count > 0) BadukAudio.PlayCapture();
                else BadukAudio.PlayStone();
            }
            lastVx = step.X;
            lastVy = step.Y;
            _board.Update(_engine, lastVx, lastVy);
        }

        _waiting = false;
        _solved = true;
        SetFeedback(Korean ? "✓ 정답 수순 완료! '다음'으로 넘어가세요." : "✓ Solution complete! Tap Next.", "#10B981", "#6EE7B7");
    }

    private async void TryMove(int vx, int vy)
    {
        if (_waiting || _solved)
            return;

        var (bx, by) = BadukPuzzleCatalog.ToBoard(vx, vy);
        if (_engine.Board[by, bx] != eTeam.None)
            return;

        PuzzleBranch? match = null;
        foreach (var b in _branches)
        {
            if (b.X == vx && b.Y == vy)
            {
                match = b;
                break;
            }
        }

        if (match == null)
        {
            if (_engine.TryPlace(bx, by, eTeam.Black, out _) != BadukPlaceStatus.Ok)
            {
                SetFeedback(Korean ? "금수(자충/패) 자리입니다." : "Illegal move.", "#EF4444", "#FCA5A5");
                return;
            }

            _streak = 0;
            Preferences.Default.Set("BadukShorts.Streak", 0);
            _streakLabel.IsVisible = false;

            _waiting = true;
            int failAttempt = _attempt;
            _board.SetHint(-1, -1);
            _board.SetWrong(vx, vy);
            _board.Update(_engine, vx, vy);
            BadukAudio.PlayStone();
            SetFeedback(Korean ? "✕ 실패! 다른 급소를 찾아보세요." : "✕ Wrong move! Try another point.", "#EF4444", "#FCA5A5");

            await Task.Delay(850);
            if (failAttempt != _attempt)
                return;

            _engine.UndoLastRound(eTeam.Black);
            _board.SetWrong(-1, -1);
            _board.Update(_engine, -1, -1);
            _waiting = false;
            return;
        }

        if (_engine.TryPlace(bx, by, eTeam.Black, out var captured) != BadukPlaceStatus.Ok)
            return;

        if (captured.Count > 0) BadukAudio.PlayCapture();
        else BadukAudio.PlayStone();

        _board.SetHint(-1, -1);
        _board.SetWrong(-1, -1);
        _board.Update(_engine, vx, vy);

        if (match.Win)
        {
            _solved = true;
            _streak++;
            Preferences.Default.Set("BadukShorts.Streak", _streak);
            _streakLabel.Text = $"🔥{_streak}";
            _streakLabel.IsVisible = true;
            BadukPuzzleProgress.MarkSolved(_puzzle.Id);
            _solvedBadge.IsVisible = true;
            SetFeedback(Korean ? $"🎉 정답입니다! (연속 {_streak}문제)" : $"🎉 Correct! (Streak: {_streak})", "#10B981", "#6EE7B7");
            return;
        }

        _waiting = true;
        int attempt = _attempt;
        SetFeedback(Korean ? "백이 응수하고 있습니다..." : "White is responding...", "#38BDF8", "#BAE6FD");
        await Task.Delay(400);
        if (attempt != _attempt)
            return;

        if (match.Rx >= 0 && match.Ry >= 0)
        {
            var (rbx, rby) = BadukPuzzleCatalog.ToBoard(match.Rx, match.Ry);
            _engine.TryPlace(rbx, rby, eTeam.White, out _);
            _board.Update(_engine, match.Rx, match.Ry);
        }

        _branches = match.Next;
        _waiting = false;
        SetFeedback(Korean ? "흑 차례입니다. 다음 수를 두세요!" : "Black to play!", "#F59E0B", "#FEF3C7");
    }

    private sealed class ShortsBoard : GraphicsView, IDrawable
    {
        private const int N = BadukPuzzleCatalog.ViewSize; // 9x9 Top-Right Corner
        private BadukEngine? _engine;
        private int _lastX = -1, _lastY = -1;
        private int _hintX = -1, _hintY = -1;
        private int _wrongX = -1, _wrongY = -1;

        internal event Action<int, int>? MoveSelected;

        internal ShortsBoard()
        {
            Drawable = this;
            var tap = new TapGestureRecognizer();
            tap.Tapped += (_, e) =>
            {
                if (e.GetPosition(this) is not { } p || Width <= 0 || Height <= 0)
                    return;

                float len = (float)Math.Min(Width, Height);
                float ox = ((float)Width - len) * 0.5f;
                float oy = ((float)Height - len) * 0.5f;
                float pad = len * 0.065f;
                float cell = (len - pad * 2f) / (N - 1);

                int vx = (int)Math.Round((p.X - ox - pad) / cell);
                int vy = (int)Math.Round((p.Y - oy - pad) / cell);
                if (vx >= 0 && vx < N && vy >= 0 && vy < N)
                    MoveSelected?.Invoke(vx, vy);
            };
            GestureRecognizers.Add(tap);
        }

        internal void Update(BadukEngine engine, int lastVx, int lastVy)
        {
            _engine = engine;
            _lastX = lastVx;
            _lastY = lastVy;
            Invalidate();
        }

        internal void SetHint(int vx, int vy)
        {
            _hintX = vx;
            _hintY = vy;
            Invalidate();
        }

        internal void SetWrong(int vx, int vy)
        {
            _wrongX = vx;
            _wrongY = vy;
            Invalidate();
        }

        public void Draw(ICanvas canvas, RectF dirtyRect)
        {
            if (_engine == null)
                return;

            float len = Math.Min(dirtyRect.Width, dirtyRect.Height);
            if (len <= 0) return;

            float ox = (dirtyRect.Width - len) * 0.5f;
            float oy = (dirtyRect.Height - len) * 0.5f;
            canvas.SaveState();
            canvas.Translate(ox, oy);

            float frame = Math.Max(4f, len * 0.018f);
            float pad = len * 0.065f;
            float cell = (len - pad * 2f) / (N - 1);
            float gridEnd = pad + (N - 1) * cell;

            // Walnut outer frame
            var frameGrad = new LinearGradientPaint
            {
                StartPoint = new Point(0, 0),
                EndPoint = new Point(1, 1),
                GradientStops = new[]
                {
                    new PaintGradientStop(0f, Color.FromArgb("#7A4E24")),
                    new PaintGradientStop(0.5f, Color.FromArgb("#5A3716")),
                    new PaintGradientStop(1f, Color.FromArgb("#3B220C"))
                }
            };
            canvas.SetFillPaint(frameGrad, new RectF(0, 0, len, len));
            canvas.FillRoundedRectangle(0, 0, len, len, 14);

            // Kaya wood surface
            float inner = len - frame * 2f;
            var woodGrad = new LinearGradientPaint
            {
                StartPoint = new Point(0, 0),
                EndPoint = new Point(1, 1),
                GradientStops = new[]
                {
                    new PaintGradientStop(0f, Color.FromArgb("#F2CF8D")),
                    new PaintGradientStop(0.45f, Color.FromArgb("#E6BA70")),
                    new PaintGradientStop(1f, Color.FromArgb("#D4A052"))
                }
            };
            canvas.SetFillPaint(woodGrad, new RectF(frame, frame, inner, inner));
            canvas.FillRoundedRectangle(frame, frame, inner, inner, 10);

            // Subtle wood grain
            for (int g = 0; g < 16; g++)
            {
                float gy = frame + (inner / 16f) * g;
                canvas.StrokeColor = (g % 2 == 0) ? Color.FromArgb("#0E6E4318") : Color.FromArgb("#0AFFF4DC");
                canvas.StrokeSize = 1.1f;
                canvas.DrawLine(frame + 4, gy, len - frame - 4, gy);
            }

            // Grid lines (Top & Right are real 1st-line edges; Left & Bottom extend slightly like a zoomed crop)
            float extend = cell * 0.32f;
            for (int i = 0; i < N; i++)
            {
                float p = pad + i * cell;
                bool isTopEdge = (i == 0);
                bool isRightEdge = (i == N - 1);

                // Horizontal lines
                canvas.StrokeColor = isTopEdge ? Color.FromArgb("#2E1B0A") : Color.FromArgb("#523519");
                canvas.StrokeSize = isTopEdge ? 2.2f : 1.1f;
                canvas.DrawLine(pad - extend, p, gridEnd, p);

                // Vertical lines
                canvas.StrokeColor = isRightEdge ? Color.FromArgb("#2E1B0A") : Color.FromArgb("#523519");
                canvas.StrokeSize = isRightEdge ? 2.2f : 1.1f;
                canvas.DrawLine(p, pad, p, gridEnd + extend);
            }

            // Real Top-Right 4-4 Star Point (화점) at vx=5, vy=3 (19x19 coords: 15, 3)
            canvas.FillColor = Color.FromArgb("#2E1B0A");
            canvas.FillCircle(pad + 5 * cell, pad + 3 * cell, Math.Max(3.2f, cell * 0.11f));

            // Stones
            float stoneR = cell * 0.45f;
            for (int vy = 0; vy < N; vy++)
            {
                for (int vx = 0; vx < N; vx++)
                {
                    var (bx, by) = BadukPuzzleCatalog.ToBoard(vx, vy);
                    var team = _engine.Board[by, bx];
                    if (team == eTeam.None)
                        continue;

                    float cx = pad + vx * cell;
                    float cy = pad + vy * cell;

                    canvas.FillColor = Color.FromArgb("#20000000");
                    canvas.FillCircle(cx + 1.8f, cy + 2.4f, stoneR * 1.03f);
                    canvas.FillColor = Color.FromArgb("#40000000");
                    canvas.FillCircle(cx + 1.2f, cy + 1.6f, stoneR);

                    if (team == eTeam.Black)
                    {
                        var blackPaint = new RadialGradientPaint
                        {
                            Center = new Point(0.35, 0.30),
                            Radius = 0.72,
                            GradientStops = new[]
                            {
                                new PaintGradientStop(0f, Color.FromArgb("#4E5563")),
                                new PaintGradientStop(0.42f, Color.FromArgb("#20232B")),
                                new PaintGradientStop(1f, Color.FromArgb("#0B0C10"))
                            }
                        };
                        canvas.SetFillPaint(blackPaint, new RectF(cx - stoneR, cy - stoneR, stoneR * 2, stoneR * 2));
                        canvas.FillCircle(cx, cy, stoneR);
                    }
                    else
                    {
                        var whitePaint = new RadialGradientPaint
                        {
                            Center = new Point(0.34, 0.28),
                            Radius = 0.75,
                            GradientStops = new[]
                            {
                                new PaintGradientStop(0f, Color.FromArgb("#FFFFFF")),
                                new PaintGradientStop(0.55f, Color.FromArgb("#F3EFE6")),
                                new PaintGradientStop(1f, Color.FromArgb("#D4CDC0"))
                            }
                        };
                        canvas.SetFillPaint(whitePaint, new RectF(cx - stoneR, cy - stoneR, stoneR * 2, stoneR * 2));
                        canvas.FillCircle(cx, cy, stoneR);
                        canvas.StrokeColor = Color.FromArgb("#809A9183");
                        canvas.StrokeSize = 0.8f;
                        canvas.DrawCircle(cx, cy, stoneR);
                    }

                    int moveNum = _engine.MoveNumbers[by, bx];
                    if (moveNum > 0)
                    {
                        canvas.FontColor = team == eTeam.Black ? Color.FromArgb("#F8FAFC") : Color.FromArgb("#0F172A");
                        canvas.FontSize = Math.Max(9f, stoneR * 0.85f);
                        canvas.DrawString(moveNum.ToString(), cx - stoneR, cy - stoneR, stoneR * 2, stoneR * 2,
                            HorizontalAlignment.Center, VerticalAlignment.Center);
                    }
                }
            }

            // Last move highlight ring
            if (_lastX >= 0 && _lastY >= 0)
            {
                float lx = pad + _lastX * cell;
                float ly = pad + _lastY * cell;
                canvas.StrokeColor = _wrongX == _lastX && _wrongY == _lastY
                    ? Color.FromArgb("#EF4444")
                    : Color.FromArgb("#38BDF8");
                canvas.StrokeSize = 2.4f;
                canvas.DrawCircle(lx, ly, stoneR * 0.85f);
            }

            // Hint marker
            if (_hintX >= 0 && _hintY >= 0)
            {
                float hx = pad + _hintX * cell;
                float hy = pad + _hintY * cell;
                canvas.FillColor = Color.FromArgb("#40F59E0B");
                canvas.FillCircle(hx, hy, stoneR * 0.72f);
                canvas.StrokeColor = Color.FromArgb("#F59E0B");
                canvas.StrokeSize = 2.4f;
                canvas.DrawCircle(hx, hy, stoneR * 0.72f);
            }

            canvas.RestoreState();
        }
    }
}

using Microsoft.Maui.Graphics;

namespace OMOK.Controls;

public class BadukBoardView : GraphicsView, IDrawable
{
    public const int BoardSize = 19;

    private readonly eTeam[,] _stones = new eTeam[BoardSize, BoardSize];
    private int _aimX = BoardSize / 2;
    private int _aimY = BoardSize / 2;
    private int _lastX = -1;
    private int _lastY = -1;
    private int _koX = -1;
    private int _koY = -1;

    public int AimX
    {
        get => _aimX;
        set { _aimX = Math.Clamp(value, 0, BoardSize - 1); Invalidate(); }
    }

    public int AimY
    {
        get => _aimY;
        set { _aimY = Math.Clamp(value, 0, BoardSize - 1); Invalidate(); }
    }

    public event Action<int, int>? CellConfirmed;

    public BadukBoardView()
    {
        Drawable = this;
        var tap = new TapGestureRecognizer();
        tap.Tapped += OnBoardTapped;
        GestureRecognizers.Add(tap);
    }

    private void OnBoardTapped(object? sender, TappedEventArgs e)
    {
        var pos = e.GetPosition(this);
        if (pos == null || Width <= 0 || Height <= 0)
            return;

        double boardLen = Math.Min(Width, Height);
        double cell = boardLen / BoardSize;
        int col = (int)Math.Floor(pos.Value.X / cell);
        int row = (int)Math.Floor(pos.Value.Y / cell);

        if (col < 0 || col >= BoardSize || row < 0 || row >= BoardSize)
            return;

        if (_aimX == col && _aimY == row && _stones[row, col] == eTeam.None)
        {
            CellConfirmed?.Invoke(col, row);
            return;
        }

        _aimX = col;
        _aimY = row;
        Invalidate();
    }

    public void MoveAim(int dx, int dy)
    {
        _aimX = Math.Clamp(_aimX + dx, 0, BoardSize - 1);
        _aimY = Math.Clamp(_aimY + dy, 0, BoardSize - 1);
        Invalidate();
    }

    public void SyncFromBoard(eTeam[,] board, int lastX = -1, int lastY = -1, int koX = -1, int koY = -1)
    {
        Array.Copy(board, _stones, board.Length);
        _lastX = lastX;
        _lastY = lastY;
        _koX = koX;
        _koY = koY;
        Invalidate();
    }

    public void PlaceAndCapture(int x, int y, eTeam team, IEnumerable<int> capturedPositions)
    {
        if (x >= 0 && x < BoardSize && y >= 0 && y < BoardSize)
        {
            _stones[y, x] = team;
            _lastX = x;
            _lastY = y;
        }
        foreach (int pos in capturedPositions)
        {
            int cx = pos % BoardSize;
            int cy = pos / BoardSize;
            if (cx >= 0 && cx < BoardSize && cy >= 0 && cy < BoardSize)
                _stones[cy, cx] = eTeam.None;
        }
        Invalidate();
    }

    public void ClearBoard()
    {
        Array.Clear(_stones, 0, _stones.Length);
        _lastX = -1;
        _lastY = -1;
        _koX = -1;
        _koY = -1;
        _aimX = BoardSize / 2;
        _aimY = BoardSize / 2;
        Invalidate();
    }

    public void Draw(ICanvas canvas, RectF dirtyRect)
    {
        float len = Math.Min(dirtyRect.Width, dirtyRect.Height);
        if (len <= 0)
            return;

        float cell = len / BoardSize;
        float half = cell * 0.5f;

        var woodGrad = new LinearGradientPaint
        {
            StartPoint = new Point(0, 0),
            EndPoint = new Point(1, 1),
            GradientStops = new[]
            {
                new PaintGradientStop(0f, Color.FromArgb("#E8C07A")),
                new PaintGradientStop(0.5f, Color.FromArgb("#DEB064")),
                new PaintGradientStop(1f, Color.FromArgb("#CC9647"))
            }
        };
        canvas.SetFillPaint(woodGrad, new RectF(0, 0, len, len));
        canvas.FillRoundedRectangle(0, 0, len, len, 10);

        canvas.StrokeColor = Color.FromArgb("#6E4B23");
        canvas.StrokeSize = 2;
        canvas.DrawRoundedRectangle(1, 1, len - 2, len - 2, 10);

        canvas.StrokeColor = Color.FromArgb("#4A3219");
        canvas.StrokeSize = 1f;
        for (int i = 0; i < BoardSize; i++)
        {
            float p = half + i * cell;
            canvas.DrawLine(p, half, p, len - half);
            canvas.DrawLine(half, p, len - half, p);
        }

        // 9 Star points (화점)
        int[] stars = { 3, 9, 15 };
        canvas.FillColor = Color.FromArgb("#3A2510");
        foreach (int sy in stars)
        {
            foreach (int sx in stars)
                canvas.FillCircle(half + sx * cell, half + sy * cell, Math.Max(2.2f, cell * 0.13f));
        }

        // Stones
        float stoneR = cell * 0.45f;
        for (int r = 0; r < BoardSize; r++)
        {
            for (int c = 0; c < BoardSize; c++)
            {
                var team = _stones[r, c];
                if (team == eTeam.None)
                    continue;

                float cx = half + c * cell;
                float cy = half + r * cell;

                canvas.FillColor = Color.FromArgb("#45000000");
                canvas.FillCircle(cx + 1.2f, cy + 1.5f, stoneR);

                if (team == eTeam.Black)
                {
                    canvas.FillColor = Color.FromArgb("#1B1D22");
                    canvas.FillCircle(cx, cy, stoneR);
                    canvas.FillColor = Color.FromArgb("#44FFFFFF");
                    canvas.FillCircle(cx - stoneR * 0.28f, cy - stoneR * 0.28f, stoneR * 0.24f);
                }
                else
                {
                    canvas.FillColor = Color.FromArgb("#F5F5F2");
                    canvas.FillCircle(cx, cy, stoneR);
                    canvas.StrokeColor = Color.FromArgb("#B8B4AC");
                    canvas.StrokeSize = 0.8f;
                    canvas.DrawCircle(cx, cy, stoneR);
                }
            }
        }

        // Ko marker
        if (_koX >= 0 && _koY >= 0)
        {
            float kx = half + _koX * cell;
            float ky = half + _koY * cell;
            float kr = cell * 0.26f;
            canvas.StrokeColor = Color.FromArgb("#F59E0B");
            canvas.StrokeSize = 1.5f;
            canvas.DrawRectangle(kx - kr, ky - kr, kr * 2, kr * 2);
        }

        // Last stone marker
        if (_lastX >= 0 && _lastY >= 0)
        {
            float lx = half + _lastX * cell;
            float ly = half + _lastY * cell;
            canvas.StrokeColor = Color.FromArgb("#38BDF8");
            canvas.StrokeSize = 1.8f;
            canvas.DrawCircle(lx, ly, stoneR * 0.4f);
        }

        // Aim reticle
        float ax = half + _aimX * cell;
        float ay = half + _aimY * cell;
        float ar = cell * 0.42f;
        canvas.StrokeColor = Color.FromArgb("#EF4444");
        canvas.StrokeSize = 1.8f;
        canvas.DrawRoundedRectangle(ax - ar, ay - ar, ar * 2, ar * 2, 3);
    }
}

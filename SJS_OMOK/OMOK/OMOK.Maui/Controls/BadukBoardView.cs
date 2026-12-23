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
    private eTeam[,]? _territoryOverlay;
    private readonly HashSet<int> _deadStones = new();

    public void SetDeadStones(IEnumerable<int> positions)
    {
        _deadStones.Clear();
        _deadStones.UnionWith(positions);
        Invalidate();
    }
    private int[,]? _moveNumbers;
    private bool _showMoveNumbers = false;

    public bool IsShowingTerritory => _territoryOverlay != null;

    public bool ShowMoveNumbers
    {
        get => _showMoveNumbers;
        set { _showMoveNumbers = value; Invalidate(); }
    }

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
        double offsetX = (Width - boardLen) * 0.5;
        double offsetY = (Height - boardLen) * 0.5;
        double pad = boardLen * 0.052;
        double gridLen = boardLen - pad * 2;
        double cell = gridLen / (BoardSize - 1);

        int col = (int)Math.Round((pos.Value.X - offsetX - pad) / cell);
        int row = (int)Math.Round((pos.Value.Y - offsetY - pad) / cell);

        if (col < 0 || col >= BoardSize || row < 0 || row >= BoardSize)
            return;

        if ((_aimX == col && _aimY == row || OMOK.Baduk.BadukAudio.IsOneTouchPlace) && _stones[row, col] == eTeam.None)
        {
            _aimX = col;
            _aimY = row;
            Invalidate();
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

    public eTeam[,] GetBoardCopy()
    {
        var copy = new eTeam[BoardSize, BoardSize];
        Array.Copy(_stones, copy, _stones.Length);
        return copy;
    }

    public void SetTerritoryOverlay(eTeam[,]? overlay)
    {
        _territoryOverlay = overlay;
        Invalidate();
    }

    public void ClearTerritoryOverlay()
    {
        if (_territoryOverlay == null)
            return;
        _territoryOverlay = null;
        Invalidate();
    }

    public void SetMoveNumbers(int[,]? moveNumbers)
    {
        _moveNumbers = moveNumbers;
        Invalidate();
    }

    public void SyncFromBoard(eTeam[,] board, int lastX = -1, int lastY = -1, int koX = -1, int koY = -1)
    {
        Array.Copy(board, _stones, board.Length);
        _lastX = lastX;
        _lastY = lastY;
        _koX = koX;
        _koY = koY;
        _deadStones.Clear();
        _territoryOverlay = null;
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
        _territoryOverlay = null;
        Invalidate();
    }

    public void ClearBoard()
    {
        Array.Clear(_stones, 0, _stones.Length);
        _lastX = -1;
        _lastY = -1;
        _koX = -1;
        _koY = -1;
        _territoryOverlay = null;
        _aimX = BoardSize / 2;
        _aimY = BoardSize / 2;
        Invalidate();
    }

    public void Draw(ICanvas canvas, RectF dirtyRect)
    {
        float len = Math.Min(dirtyRect.Width, dirtyRect.Height);
        if (len <= 0)
            return;

        float ox = (dirtyRect.Width - len) * 0.5f;
        float oy = (dirtyRect.Height - len) * 0.5f;
        canvas.SaveState();
        canvas.Translate(ox, oy);

        float frame = Math.Max(3f, len * 0.014f);
        float pad = len * 0.052f;
        float gridLen = len - pad * 2f;
        float cell = gridLen / (BoardSize - 1);

        // Outer walnut bevel frame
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
        canvas.FillRoundedRectangle(0, 0, len, len, 12);

        // Rich Kaya wood surface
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
        float innerLen = len - frame * 2f;
        canvas.SetFillPaint(woodGrad, new RectF(frame, frame, innerLen, innerLen));
        canvas.FillRoundedRectangle(frame, frame, innerLen, innerLen, 9);

        // Subtle natural wood grain lines
        canvas.SaveState();
        for (int g = 0; g < 22; g++)
        {
            float gy = frame + (innerLen / 22f) * g + (g % 3) * 1.3f;
            canvas.StrokeColor = (g % 2 == 0) ? Color.FromArgb("#0E6E4318") : Color.FromArgb("#0AFFF4DC");
            canvas.StrokeSize = (g % 3 == 0) ? 1.5f : 0.85f;
            canvas.DrawLine(frame + 4, gy, len - frame - 4, gy);
        }
        canvas.RestoreState();

        // Inner bevel highlight
        canvas.StrokeColor = Color.FromArgb("#40FFF7E2");
        canvas.StrokeSize = 1.2f;
        canvas.DrawRoundedRectangle(frame + 0.6f, frame + 0.6f, innerLen - 1.2f, innerLen - 1.2f, 9);

        // Go coordinate labels (A..T skipping I, 19..1)
        const string goCols = "ABCDEFGHJKLMNOPQRST";
        float fontSize = Math.Max(7f, pad * 0.40f);
        canvas.FontColor = Color.FromArgb("#784E24");
        canvas.FontSize = fontSize;
        for (int i = 0; i < BoardSize; i++)
        {
            float p = pad + i * cell;
            string colChar = goCols[i].ToString();
            string rowNum = (BoardSize - i).ToString();
            canvas.DrawString(colChar, p - cell * 0.4f, frame + 1f, cell * 0.8f, pad - frame - 2f, HorizontalAlignment.Center, VerticalAlignment.Center);
            canvas.DrawString(rowNum, frame + 1f, p - cell * 0.4f, pad - frame - 2f, cell * 0.8f, HorizontalAlignment.Center, VerticalAlignment.Center);
        }

        // Grid lines
        for (int i = 0; i < BoardSize; i++)
        {
            float p = pad + i * cell;
            bool isEdge = (i == 0 || i == BoardSize - 1);
            canvas.StrokeColor = isEdge ? Color.FromArgb("#3A230E") : Color.FromArgb("#523519");
            canvas.StrokeSize = isEdge ? 1.5f : 0.85f;
            canvas.DrawLine(p, pad, p, len - pad);
            canvas.DrawLine(pad, p, len - pad, p);
        }

        // 9 Star points (화점)
        int[] stars = { 3, 9, 15 };
        canvas.FillColor = Color.FromArgb("#2E1B0A");
        foreach (int sy in stars)
        {
            foreach (int sx in stars)
                canvas.FillCircle(pad + sx * cell, pad + sy * cell, Math.Max(2.2f, cell * 0.13f));
        }

        // Stones
        float stoneR = cell * 0.46f;
        for (int r = 0; r < BoardSize; r++)
        {
            for (int c = 0; c < BoardSize; c++)
            {
                var team = _stones[r, c];
                if (team == eTeam.None)
                    continue;

                float cx = pad + c * cell;
                float cy = pad + r * cell;

                // Soft multi-layer drop shadow
                canvas.FillColor = Color.FromArgb("#1E000000");
                canvas.FillCircle(cx + 1.5f, cy + 2.0f, stoneR * 1.03f);
                canvas.FillColor = Color.FromArgb("#3D000000");
                canvas.FillCircle(cx + 1.0f, cy + 1.4f, stoneR);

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
                    canvas.StrokeColor = Color.FromArgb("#26FFFFFF");
                    canvas.StrokeSize = 0.5f;
                    canvas.DrawCircle(cx, cy, stoneR);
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
                    canvas.StrokeSize = 0.75f;
                    canvas.DrawCircle(cx, cy, stoneR);
                }

                if (_deadStones.Contains(r * BoardSize + c))
                {
                    float radius = stoneR * 0.52f;
                    canvas.StrokeColor = Color.FromArgb("#FF365B");
                    canvas.StrokeSize = Math.Max(2f, stoneR * 0.22f);
                    canvas.DrawLine(cx - radius, cy - radius, cx + radius, cy + radius);
                    canvas.DrawLine(cx - radius, cy + radius, cx + radius, cy - radius);
                    continue;
                }

                if (_showMoveNumbers && _moveNumbers != null && _moveNumbers[r, c] > 0)
                {
                    canvas.FontColor = team == eTeam.Black ? Color.FromArgb("#E2E8F0") : Color.FromArgb("#0F172A");
                    canvas.FontSize = Math.Max(7f, stoneR * 0.92f);
                    canvas.DrawString(_moveNumbers[r, c].ToString(), cx - stoneR, cy - stoneR, stoneR * 2, stoneR * 2,
                        HorizontalAlignment.Center, VerticalAlignment.Center);
                }
            }
        }

        // Territory estimation overlay (형세 판단)
        if (_territoryOverlay != null)
        {
            float tr = cell * 0.19f;
            for (int r = 0; r < BoardSize; r++)
            {
                for (int c = 0; c < BoardSize; c++)
                {
                    if (_stones[r, c] != eTeam.None)
                        continue;

                    var owner = _territoryOverlay[r, c];
                    if (owner == eTeam.None)
                        continue;

                    float tx = pad + c * cell;
                    float ty = pad + r * cell;
                    if (owner == eTeam.Black)
                    {
                        canvas.FillColor = Color.FromArgb("#D014171F");
                        canvas.FillRectangle(tx - tr, ty - tr, tr * 2, tr * 2);
                        canvas.StrokeColor = Color.FromArgb("#88FFFFFF");
                        canvas.StrokeSize = 0.8f;
                        canvas.DrawRectangle(tx - tr, ty - tr, tr * 2, tr * 2);
                    }
                    else
                    {
                        canvas.FillColor = Color.FromArgb("#E6F8FAFC");
                        canvas.FillRectangle(tx - tr, ty - tr, tr * 2, tr * 2);
                        canvas.StrokeColor = Color.FromArgb("#99475569");
                        canvas.StrokeSize = 0.8f;
                        canvas.DrawRectangle(tx - tr, ty - tr, tr * 2, tr * 2);
                    }
                }
            }
        }

        // Ko marker
        if (_koX >= 0 && _koY >= 0)
        {
            float kx = pad + _koX * cell;
            float ky = pad + _koY * cell;
            float kr = cell * 0.27f;
            canvas.FillColor = Color.FromArgb("#28F59E0B");
            canvas.FillRectangle(kx - kr, ky - kr, kr * 2, kr * 2);
            canvas.StrokeColor = Color.FromArgb("#F59E0B");
            canvas.StrokeSize = 1.6f;
            canvas.DrawRectangle(kx - kr, ky - kr, kr * 2, kr * 2);
        }

        // Last stone marker
        if (_lastX >= 0 && _lastY >= 0)
        {
            float lx = pad + _lastX * cell;
            float ly = pad + _lastY * cell;
            bool isBlack = _stones[_lastY, _lastX] == eTeam.Black;
            canvas.StrokeColor = isBlack ? Color.FromArgb("#38BDF8") : Color.FromArgb("#0284C7");
            canvas.StrokeSize = 1.8f;
            canvas.DrawCircle(lx, ly, stoneR * 0.42f);
            canvas.FillColor = isBlack ? Color.FromArgb("#AA38BDF8") : Color.FromArgb("#AA0284C7");
            canvas.FillCircle(lx, ly, stoneR * 0.14f);
        }

        // Sleek corner-bracket aim reticle
        float ax = pad + _aimX * cell;
        float ay = pad + _aimY * cell;
        float ar = cell * 0.44f;
        float ab = ar * 0.55f;

        if (_stones[_aimY, _aimX] == eTeam.None)
        {
            canvas.FillColor = Color.FromArgb("#28EF4444");
            canvas.FillCircle(ax, ay, stoneR * 0.6f);
        }

        canvas.StrokeColor = Color.FromArgb("#EF4444");
        canvas.StrokeSize = 1.9f;
        canvas.DrawLine(ax - ar, ay - ar, ax - ar + ab, ay - ar);
        canvas.DrawLine(ax - ar, ay - ar, ax - ar, ay - ar + ab);
        canvas.DrawLine(ax + ar, ay - ar, ax + ar - ab, ay - ar);
        canvas.DrawLine(ax + ar, ay - ar, ax + ar, ay - ar + ab);
        canvas.DrawLine(ax - ar, ay + ar, ax - ar + ab, ay + ar);
        canvas.DrawLine(ax - ar, ay + ar, ax - ar, ay + ar - ab);
        canvas.DrawLine(ax + ar, ay + ar, ax + ar - ab, ay + ar);
        canvas.DrawLine(ax + ar, ay + ar, ax + ar, ay + ar - ab);

        canvas.RestoreState();
    }
}

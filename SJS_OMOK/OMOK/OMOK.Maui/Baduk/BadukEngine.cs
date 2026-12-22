namespace OMOK.Baduk;

public enum BadukPlaceStatus
{
    Ok,
    InvalidCell,
    Suicide,
    KoViolation
}

public sealed record BadukSituation(
    eTeam[,] TerritoryMap,
    int BlackTerritory,
    int WhiteTerritory,
    int BlackCaptures,
    int WhiteCaptures,
    double BlackTotal,
    double WhiteTotal,
    double Diff,
    eTeam LeadingTeam);

public enum BadukAiDifficulty
{
    Easy = 0,
    Normal = 1,
    Hard = 2
}

public sealed class BadukEngine
{
    public const int Size = 19;
    public const float Komi = 6.5f;

    private sealed record Snapshot(
        eTeam[,] Board,
        int[,] MoveNumbers,
        int KoX,
        int KoY,
        int PassCount,
        int BlackCaptures,
        int WhiteCaptures,
        int MoveCount,
        int LastX,
        int LastY,
        eTeam CurrentTurn);

    public eTeam[,] Board { get; } = new eTeam[Size, Size];
    public int[,] MoveNumbers { get; } = new int[Size, Size];
    public int KoX { get; private set; } = -1;
    public int KoY { get; private set; } = -1;
    public int PassCount { get; private set; }
    public int BlackCaptures { get; private set; }
    public int WhiteCaptures { get; private set; }
    public int MoveCount { get; private set; }
    public int LastX { get; private set; } = -1;
    public int LastY { get; private set; } = -1;
    public eTeam CurrentTurn { get; private set; } = eTeam.Black;
    public bool CanUndo => _history.Count > 0;

    private static readonly int[] Dx = { 1, -1, 0, 0 };
    private static readonly int[] Dy = { 0, 0, 1, -1 };
    private readonly Random _rng = new();
    private readonly Stack<Snapshot> _history = new();

    private void PushSnapshot()
    {
        var b = new eTeam[Size, Size];
        var m = new int[Size, Size];
        Array.Copy(Board, b, Board.Length);
        Array.Copy(MoveNumbers, m, MoveNumbers.Length);
        _history.Push(new Snapshot(b, m, KoX, KoY, PassCount, BlackCaptures, WhiteCaptures, MoveCount, LastX, LastY, CurrentTurn));
    }

    private void RestoreSnapshot(Snapshot s)
    {
        Array.Copy(s.Board, Board, Board.Length);
        Array.Copy(s.MoveNumbers, MoveNumbers, MoveNumbers.Length);
        KoX = s.KoX;
        KoY = s.KoY;
        PassCount = s.PassCount;
        BlackCaptures = s.BlackCaptures;
        WhiteCaptures = s.WhiteCaptures;
        MoveCount = s.MoveCount;
        LastX = s.LastX;
        LastY = s.LastY;
        CurrentTurn = s.CurrentTurn;
    }

    public bool UndoLastRound(eTeam humanTeam = eTeam.Black)
    {
        if (_history.Count == 0)
            return false;

        while (_history.Count > 0)
        {
            var snap = _history.Pop();
            RestoreSnapshot(snap);
            if (CurrentTurn == humanTeam)
                return true;
        }
        return true;
    }

    public void Reset()
    {
        Array.Clear(Board, 0, Board.Length);
        Array.Clear(MoveNumbers, 0, MoveNumbers.Length);
        _history.Clear();
        KoX = -1;
        KoY = -1;
        PassCount = 0;
        BlackCaptures = 0;
        WhiteCaptures = 0;
        MoveCount = 0;
        LastX = -1;
        LastY = -1;
        CurrentTurn = eTeam.Black;
    }

    public bool Pass(out bool bothPassed)
    {
        PushSnapshot();
        KoX = -1;
        KoY = -1;
        LastX = -1;
        LastY = -1;
        PassCount++;
        CurrentTurn = CurrentTurn == eTeam.Black ? eTeam.White : eTeam.Black;
        bothPassed = PassCount >= 2;
        return true;
    }

    public BadukPlaceStatus TryPlace(int x, int y, eTeam team, out List<(int X, int Y)> captured)
    {
        captured = new List<(int X, int Y)>();
        if (x < 0 || y < 0 || x >= Size || y >= Size || Board[y, x] != eTeam.None)
            return BadukPlaceStatus.InvalidCell;

        if (x == KoX && y == KoY)
            return BadukPlaceStatus.KoViolation;

        PushSnapshot();

        eTeam opp = team == eTeam.Black ? eTeam.White : eTeam.Black;
        Board[y, x] = team;

        for (int d = 0; d < 4; d++)
        {
            int nx = x + Dx[d];
            int ny = y + Dy[d];
            if (nx < 0 || ny < 0 || nx >= Size || ny >= Size || Board[ny, nx] != opp)
                continue;

            var (oppGroup, oppLibs) = CollectGroup(nx, ny, opp);
            if (oppLibs == 0)
            {
                foreach (var pt in oppGroup)
                {
                    Board[pt.Y, pt.X] = eTeam.None;
                    MoveNumbers[pt.Y, pt.X] = 0;
                    captured.Add(pt);
                }
            }
        }

        var (myGroup, myLibs) = CollectGroup(x, y, team);
        if (myLibs == 0 && captured.Count == 0)
        {
            _history.Pop();
            Board[y, x] = eTeam.None;
            return BadukPlaceStatus.Suicide;
        }

        if (captured.Count == 1 && myGroup.Count == 1 && myLibs == 1)
        {
            KoX = captured[0].X;
            KoY = captured[0].Y;
        }
        else
        {
            KoX = -1;
            KoY = -1;
        }

        if (team == eTeam.Black)
            BlackCaptures += captured.Count;
        else
            WhiteCaptures += captured.Count;

        MoveCount++;
        MoveNumbers[y, x] = MoveCount;
        LastX = x;
        LastY = y;
        PassCount = 0;
        CurrentTurn = opp;
        return BadukPlaceStatus.Ok;
    }

    public (List<(int X, int Y)> Group, int Liberties) CollectGroup(int sx, int sy, eTeam color)
    {
        var group = new List<(int X, int Y)>();
        bool[,] visited = new bool[Size, Size];
        bool[,] libVisited = new bool[Size, Size];
        var stack = new Stack<(int X, int Y)>();
        stack.Push((sx, sy));
        visited[sy, sx] = true;
        int liberties = 0;

        while (stack.Count > 0)
        {
            var cur = stack.Pop();
            group.Add(cur);

            for (int d = 0; d < 4; d++)
            {
                int nx = cur.X + Dx[d];
                int ny = cur.Y + Dy[d];
                if (nx < 0 || ny < 0 || nx >= Size || ny >= Size)
                    continue;

                if (Board[ny, nx] == eTeam.None)
                {
                    if (!libVisited[ny, nx])
                    {
                        libVisited[ny, nx] = true;
                        liberties++;
                    }
                }
                else if (Board[ny, nx] == color && !visited[ny, nx])
                {
                    visited[ny, nx] = true;
                    stack.Push((nx, ny));
                }
            }
        }

        return (group, liberties);
    }

    public (float BlackScore, float WhiteScore) ComputeScore()
    {
        int blackTerr = 0;
        int whiteTerr = 0;
        bool[,] visited = new bool[Size, Size];

        for (int y = 0; y < Size; y++)
        {
            for (int x = 0; x < Size; x++)
            {
                if (Board[y, x] != eTeam.None || visited[y, x])
                    continue;

                int count = 0;
                bool touchesBlack = false;
                bool touchesWhite = false;
                var stack = new Stack<(int X, int Y)>();
                stack.Push((x, y));
                visited[y, x] = true;

                while (stack.Count > 0)
                {
                    var cur = stack.Pop();
                    count++;
                    for (int d = 0; d < 4; d++)
                    {
                        int nx = cur.X + Dx[d];
                        int ny = cur.Y + Dy[d];
                        if (nx < 0 || ny < 0 || nx >= Size || ny >= Size)
                            continue;
                        if (Board[ny, nx] == eTeam.Black) touchesBlack = true;
                        else if (Board[ny, nx] == eTeam.White) touchesWhite = true;
                        else if (!visited[ny, nx])
                        {
                            visited[ny, nx] = true;
                            stack.Push((nx, ny));
                        }
                    }
                }

                if (touchesBlack && !touchesWhite) blackTerr += count;
                else if (touchesWhite && !touchesBlack) whiteTerr += count;
            }
        }

        return (blackTerr + BlackCaptures, whiteTerr + WhiteCaptures + Komi);
    }

    public BadukSituation EstimateSituation()
        => EstimateSituation(Board, BlackCaptures, WhiteCaptures);

    public static BadukSituation EstimateSituation(eTeam[,] board, int blackCaptures, int whiteCaptures)
    {
        double[,] inf = new double[Size, Size];
        for (int y = 0; y < Size; y++)
        {
            for (int x = 0; x < Size; x++)
            {
                if (board[y, x] == eTeam.Black) inf[y, x] = 64.0;
                else if (board[y, x] == eTeam.White) inf[y, x] = -64.0;
            }
        }

        double[,] next = new double[Size, Size];
        for (int iter = 0; iter < 6; iter++)
        {
            for (int y = 0; y < Size; y++)
            {
                for (int x = 0; x < Size; x++)
                {
                    if (board[y, x] != eTeam.None)
                    {
                        next[y, x] = inf[y, x];
                        continue;
                    }

                    double sum = 0;
                    int cnt = 0;
                    for (int d = 0; d < 4; d++)
                    {
                        int nx = x + Dx[d];
                        int ny = y + Dy[d];
                        if (nx < 0 || ny < 0 || nx >= Size || ny >= Size)
                            continue;
                        sum += inf[ny, nx];
                        cnt++;
                    }
                    double avg = cnt > 0 ? sum / cnt : 0;
                    next[y, x] = inf[y, x] * 0.35 + avg * 0.65;
                }
            }
            (inf, next) = (next, inf);
        }

        var map = new eTeam[Size, Size];
        int blackTerr = 0;
        int whiteTerr = 0;

        for (int y = 0; y < Size; y++)
        {
            for (int x = 0; x < Size; x++)
            {
                if (board[y, x] != eTeam.None)
                    continue;

                if (inf[y, x] >= 6.0)
                {
                    map[y, x] = eTeam.Black;
                    blackTerr++;
                }
                else if (inf[y, x] <= -6.0)
                {
                    map[y, x] = eTeam.White;
                    whiteTerr++;
                }
            }
        }

        double blackTotal = blackTerr + blackCaptures;
        double whiteTotal = whiteTerr + whiteCaptures + Komi;
        double diff = blackTotal - whiteTotal;
        eTeam lead = diff > 0 ? eTeam.Black : eTeam.White;

        return new BadukSituation(map, blackTerr, whiteTerr, blackCaptures, whiteCaptures, blackTotal, whiteTotal, diff, lead);
    }

    public (bool IsPass, int X, int Y) ChooseAiMove(eTeam aiTeam, BadukAiDifficulty difficulty = BadukAiDifficulty.Normal)
    {
        eTeam opp = aiTeam == eTeam.Black ? eTeam.White : eTeam.Black;
        int bestScore = int.MinValue;
        int bestX = -1, bestY = -1;

        int noiseMax = difficulty switch
        {
            BadukAiDifficulty.Easy => 40,
            BadukAiDifficulty.Hard => 2,
            _ => 8
        };

        for (int y = 0; y < Size; y++)
        {
            for (int x = 0; x < Size; x++)
            {
                if (Board[y, x] != eTeam.None || (x == KoX && y == KoY))
                    continue;

                int score = EvaluateMove(x, y, aiTeam, opp);
                if (score == int.MinValue)
                    continue;

                if (difficulty == BadukAiDifficulty.Hard && (x == 3 || x == 9 || x == 15) && (y == 3 || y == 9 || y == 15))
                    score += 8;

                score += _rng.Next(0, noiseMax);
                if (score > bestScore)
                {
                    bestScore = score;
                    bestX = x;
                    bestY = y;
                }
            }
        }

        if (bestX < 0 || bestScore < -50)
            return (true, -1, -1);

        return (false, bestX, bestY);
    }

    private int EvaluateMove(int x, int y, eTeam aiTeam, eTeam opp)
    {
        Board[y, x] = aiTeam;
        int captureCount = 0;
        int atariOppBonus = 0;
        int saveOwnBonus = 0;
        int friendlyAdj = 0;
        int oppAdj = 0;

        var removed = new List<(int X, int Y)>();
        for (int d = 0; d < 4; d++)
        {
            int nx = x + Dx[d];
            int ny = y + Dy[d];
            if (nx < 0 || ny < 0 || nx >= Size || ny >= Size)
                continue;

            if (Board[ny, nx] == opp)
            {
                oppAdj++;
                var (g, libs) = CollectGroup(nx, ny, opp);
                if (libs == 0)
                {
                    captureCount += g.Count;
                    removed.AddRange(g);
                }
                else if (libs == 1)
                {
                    atariOppBonus += g.Count * 22;
                }
            }
            else if (Board[ny, nx] == aiTeam)
            {
                friendlyAdj++;
            }
        }

        var (myGroup, myLibs) = CollectGroup(x, y, aiTeam);
        Board[y, x] = eTeam.None;

        if (myLibs == 0 && captureCount == 0)
            return int.MinValue; // Suicide

        // Avoid filling own true eye unless capturing
        if (captureCount == 0 && friendlyAdj == 4)
            return -100;

        // Check if placing here extends an atari friendly group
        if (myGroup.Count > 1 && myLibs >= 2)
            saveOwnBonus += myGroup.Count * 10;

        int score = captureCount * 80 + atariOppBonus + saveOwnBonus + myLibs * 5;
        score += oppAdj * 6 + friendlyAdj * 4;

        // Opening star points / 3-4 / 4-4 heuristics
        bool isStar = (x == 3 || x == 9 || x == 15) && (y == 3 || y == 9 || y == 15);
        if (isStar) score += 16;

        int edgeDistX = Math.Min(x, Size - 1 - x);
        int edgeDistY = Math.Min(y, Size - 1 - y);
        if (edgeDistX == 0 || edgeDistY == 0) score -= 10;
        else if ((edgeDistX == 2 || edgeDistX == 3) && (edgeDistY == 2 || edgeDistY == 3)) score += 12;

        return score;
    }
}

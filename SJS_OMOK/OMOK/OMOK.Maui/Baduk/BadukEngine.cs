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

    public void Reset(int handicap = 0)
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

        if (handicap >= 2)
        {
            (int X, int Y)[] pts =
            {
                (15, 3), (3, 15), (15, 15), (3, 3),
                (9, 9), (3, 9), (15, 9), (9, 3), (9, 15)
            };
            int count = Math.Clamp(handicap, 2, 9);
            // For 2,3,4 use corners; for 5 use 4 corners + tengen; for 6 use 4 corners + sides; for 7 add tengen; for 8,9 use all
            var chosen = count switch
            {
                2 => new[] { pts[0], pts[1] },
                3 => new[] { pts[0], pts[1], pts[2] },
                4 => new[] { pts[0], pts[1], pts[2], pts[3] },
                5 => new[] { pts[0], pts[1], pts[2], pts[3], pts[4] },
                6 => new[] { pts[0], pts[1], pts[2], pts[3], pts[5], pts[6] },
                7 => new[] { pts[0], pts[1], pts[2], pts[3], pts[4], pts[5], pts[6] },
                8 => new[] { pts[0], pts[1], pts[2], pts[3], pts[5], pts[6], pts[7], pts[8] },
                _ => pts
            };
            foreach (var p in chosen)
                Board[p.Y, p.X] = eTeam.Black;
            CurrentTurn = eTeam.White;
        }
        else
        {
            CurrentTurn = eTeam.Black;
        }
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

    public (float BlackScore, float WhiteScore, IReadOnlyList<int> DeadPositions) ComputeScore()
    {
        var dead = BadukDeadStones.Find(Board);
        var scoredBoard = (eTeam[,])Board.Clone();
        int blackPrisoners = BlackCaptures;
        int whitePrisoners = WhiteCaptures;
        foreach (int point in dead)
        {
            int y = point / Size;
            int x = point % Size;
            if (scoredBoard[y, x] == eTeam.Black)
                whitePrisoners++;
            else
                blackPrisoners++;
            scoredBoard[y, x] = eTeam.None;
        }

        int blackTerr = 0;
        int whiteTerr = 0;
        bool[,] visited = new bool[Size, Size];

        for (int y = 0; y < Size; y++)
        {
            for (int x = 0; x < Size; x++)
            {
                if (scoredBoard[y, x] != eTeam.None || visited[y, x])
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
                        if (scoredBoard[ny, nx] == eTeam.Black) touchesBlack = true;
                        else if (scoredBoard[ny, nx] == eTeam.White) touchesWhite = true;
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

        return (blackTerr + blackPrisoners, whiteTerr + whitePrisoners + Komi, dead);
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

    public (bool IsPass, int X, int Y) ChooseAiMove(eTeam aiTeam, BadukAiDifficulty difficulty = BadukAiDifficulty.Normal, int userLevel = -1)
    {
        eTeam opponent = aiTeam == eTeam.Black ? eTeam.White : eTeam.Black;
        int noise = userLevel >= 0
            ? Math.Max(1, 20 - (int)Math.Round(Math.Clamp(userLevel, 0, 27) * 19.0 / 27.0))
            : difficulty switch
            {
                BadukAiDifficulty.Easy => 12,
                BadukAiDifficulty.Hard => 2,
                _ => 5
            };

        var candidates = new List<(int X, int Y, int Score)>();
        for (int y = 0; y < Size; y++)
        {
            for (int x = 0; x < Size; x++)
            {
                if (Board[y, x] != eTeam.None || (x == KoX && y == KoY))
                    continue;

                int score = EvaluateMove(x, y, aiTeam, opponent);
                if (score > 0)
                    candidates.Add((x, y, score + _rng.Next(noise)));
            }
        }

        int searchWidth = userLevel >= 0
            ? Math.Clamp(userLevel, 0, 27) switch
            {
                <= 4 => 1,
                <= 8 => 3,
                <= 13 => 6,
                <= 18 => 9,
                _ => 14
            }
            : difficulty switch
            {
                BadukAiDifficulty.Hard => 12,
                BadukAiDifficulty.Normal => 5,
                _ => 1
            };

        double bestScore = double.NegativeInfinity;
        int bestX = -1;
        int bestY = -1;
        foreach (var candidate in candidates.OrderByDescending(move => move.Score).Take(searchWidth))
        {
            double score = candidate.Score;
            if (difficulty != BadukAiDifficulty.Easy)
                score -= MeasureCaptureThreat(candidate.X, candidate.Y, aiTeam, opponent);

            if (score > bestScore)
            {
                bestScore = score;
                bestX = candidate.X;
                bestY = candidate.Y;
            }
        }

        return (bestX < 0, bestX, bestY);
    }

    private int MeasureCaptureThreat(int x, int y, eTeam team, eTeam opponent)
    {
        if (TryPlace(x, y, team, out _) != BadukPlaceStatus.Ok)
            return 0;

        try
        {
            // Groups sharing their last liberty can all be taken by one reply.
            var threatenedByPoint = new Dictionary<(int X, int Y), int>();
            var visited = new HashSet<(int X, int Y)>();
            for (int row = 0; row < Size; row++)
            {
                for (int col = 0; col < Size; col++)
                {
                    if (Board[row, col] != team || visited.Contains((col, row)))
                        continue;

                    var (group, liberties) = CollectGroup(col, row, team);
                    visited.UnionWith(group);
                    if (liberties != 1)
                        continue;

                    var liberty = FindLastLiberty(group);
                    threatenedByPoint[liberty] = threatenedByPoint.GetValueOrDefault(liberty) + group.Count;
                }
            }

            foreach (var reply in threatenedByPoint.OrderByDescending(entry => entry.Value))
            {
                if (TryPlace(reply.Key.X, reply.Key.Y, opponent, out var captured) != BadukPlaceStatus.Ok)
                    continue;

                int loss = captured.Count;
                RestoreSnapshot(_history.Pop());
                return loss * 65;
            }

            return 0;
        }
        finally
        {
            RestoreSnapshot(_history.Pop());
        }
    }

    private (int X, int Y) FindLastLiberty(List<(int X, int Y)> group)
    {
        foreach (var stone in group)
        {
            for (int direction = 0; direction < Dx.Length; direction++)
            {
                int x = stone.X + Dx[direction];
                int y = stone.Y + Dy[direction];
                if (x >= 0 && x < Size && y >= 0 && y < Size && Board[y, x] == eTeam.None)
                    return (x, y);
            }
        }

        throw new InvalidOperationException("The group has no liberties.");
    }

    private int EvaluateMove(int x, int y, eTeam team, eTeam opponent)
    {
        int edgeX = Math.Min(x, Size - 1 - x);
        int edgeY = Math.Min(y, Size - 1 - y);
        int closestStone = 7;
        int nearbyFriendly = 0;
        int nearbyEnemy = 0;
        for (int ny = Math.Max(0, y - 6); ny <= Math.Min(Size - 1, y + 6); ny++)
        {
            for (int nx = Math.Max(0, x - 6); nx <= Math.Min(Size - 1, x + 6); nx++)
            {
                if (Board[ny, nx] == eTeam.None)
                    continue;

                int distance = Math.Max(Math.Abs(nx - x), Math.Abs(ny - y));
                closestStone = Math.Min(closestStone, distance);
                if (distance <= 2)
                {
                    if (Board[ny, nx] == team)
                        nearbyFriendly++;
                    else
                        nearbyEnemy++;
                }
            }
        }

        // Prefer open corner points, then playable extensions along a side.
        int line = Math.Min(edgeX, edgeY);
        int score = line switch { 0 => -13, 1 => -6, 2 or 3 => 9, _ => 0 };
        if (edgeX is 2 or 3 && edgeY is 2 or 3 && (edgeX == 3 || edgeY == 3))
            score += closestStone >= 5 ? 27 : 0;
        score += Math.Min(closestStone, 4) * 3;
        score -= nearbyFriendly * 5;

        int rescuedStones = 0;
        int friendlyNeighbors = 0;
        int neighbors = 0;
        var checkedFriendly = new HashSet<(int X, int Y)>();
        for (int d = 0; d < Dx.Length; d++)
        {
            int nx = x + Dx[d];
            int ny = y + Dy[d];
            if (nx < 0 || nx >= Size || ny < 0 || ny >= Size)
                continue;

            neighbors++;
            if (Board[ny, nx] != team)
                continue;

            friendlyNeighbors++;
            if (checkedFriendly.Contains((nx, ny)))
                continue;

            var (group, liberties) = CollectGroup(nx, ny, team);
            checkedFriendly.UnionWith(group);
            if (liberties == 1)
                rescuedStones += group.Count;
        }

        if (TryPlace(x, y, team, out var captured) != BadukPlaceStatus.Ok)
            return int.MinValue;

        try
        {
            var (ownGroup, ownLiberties) = CollectGroup(x, y, team);
            if (captured.Count == 0 && friendlyNeighbors == neighbors && rescuedStones == 0)
                return int.MinValue;

            score += captured.Count * 65;
            if (ownLiberties == 1)
                score -= 28 + ownGroup.Count * 14;
            else
                score += rescuedStones * 28 + Math.Min(ownLiberties, 4) * 2;

            var checkedEnemies = new HashSet<(int X, int Y)>();
            for (int d = 0; d < Dx.Length; d++)
            {
                int nx = x + Dx[d];
                int ny = y + Dy[d];
                if (nx < 0 || nx >= Size || ny < 0 || ny >= Size || Board[ny, nx] != opponent ||
                    checkedEnemies.Contains((nx, ny)))
                    continue;

                var (group, liberties) = CollectGroup(nx, ny, opponent);
                checkedEnemies.UnionWith(group);
                if (liberties == 1 && ownLiberties > 1)
                    score += 10 + group.Count * 3;
            }

            // Avoid filling friendly space with no opposing pressure.
            if (nearbyEnemy == 0 && nearbyFriendly >= 4 && rescuedStones == 0 && captured.Count == 0)
                score -= 20;

            return score;
        }
        finally
        {
            RestoreSnapshot(_history.Pop());
        }
    }
}

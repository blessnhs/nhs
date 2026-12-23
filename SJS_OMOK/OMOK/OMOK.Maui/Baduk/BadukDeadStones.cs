namespace OMOK.Baduk;

internal static class BadukDeadStones
{
    internal static List<int> Find(eTeam[,] board)
    {
        const int size = BadukEngine.Size;
        var groups = new List<List<int>>();
        var labels = new int[size * size];
        Array.Fill(labels, -1);
        for (int point = 0; point < labels.Length; point++)
        {
            var color = board[point / size, point % size];
            if (color == eTeam.None || labels[point] >= 0)
                continue;

            var group = new List<int> { point };
            labels[point] = groups.Count;
            for (int i = 0; i < group.Count; i++)
            {
                foreach (int next in Neighbors(group[i]))
                {
                    if (labels[next] >= 0 || board[next / size, next % size] != color)
                        continue;
                    labels[next] = groups.Count;
                    group.Add(next);
                }
            }
            groups.Add(group);
        }

        var eyes = new int[groups.Count];
        for (int point = 0; point < labels.Length; point++)
        {
            if (labels[point] >= 0)
                continue;
            int[] neighbors = Neighbors(point).ToArray();
            int owner = labels[neighbors[0]];
            if (owner < 0 || neighbors.Any(next => labels[next] != owner))
                continue;

            int row = point / size;
            int col = point % size;
            var color = board[neighbors[0] / size, neighbors[0] % size];
            int doubtfulCorners = 0;
            foreach (int dy in new[] { -1, 1 })
                foreach (int dx in new[] { -1, 1 })
                    if (row + dy >= 0 && row + dy < size && col + dx >= 0 && col + dx < size &&
                        board[row + dy, col + dx] != color)
                        doubtfulCorners++;

            if (doubtfulCorners <= (neighbors.Length == 4 ? 1 : 0))
                eyes[owner]++;
        }

        var dead = new List<int>();
        for (int id = 0; id < groups.Count; id++)
        {
            var group = groups[id];
            var liberties = group.SelectMany(Neighbors).Where(next => labels[next] < 0).Distinct().ToArray();
            if (liberties.Length != 1)
                continue;

            var boundary = group.Append(liberties[0]).SelectMany(Neighbors);
            if (boundary.All(next => labels[next] == id || next == liberties[0] ||
                (labels[next] >= 0 && eyes[labels[next]] >= 2 &&
                 board[next / size, next % size] != board[group[0] / size, group[0] % size])))
                dead.AddRange(group);
        }

        return dead;
    }

    private static IEnumerable<int> Neighbors(int point)
    {
        const int size = BadukEngine.Size;
        if (point >= size) yield return point - size;
        if (point < size * (size - 1)) yield return point + size;
        if (point % size != 0) yield return point - 1;
        if (point % size != size - 1) yield return point + 1;
    }
}

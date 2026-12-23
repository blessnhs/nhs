#pragma once

#include <array>
#include <vector>

namespace BadukScoring
{
	template<int Size>
	std::vector<int> FindDeadStones(const std::array<int, Size * Size>& board)
	{
		auto visitNeighbors = [](int point, auto visit)
		{
			if (point >= Size) visit(point - Size);
			if (point < Size * (Size - 1)) visit(point + Size);
			if (point % Size != 0) visit(point - 1);
			if (point % Size != Size - 1) visit(point + 1);
		};

		std::array<int, Size * Size> labels;
		labels.fill(-1);
		std::vector<std::vector<int>> groups;
		for (int point = 0; point < Size * Size; ++point)
		{
			if (!board[point] || labels[point] >= 0)
				continue;
			const int id = static_cast<int>(groups.size());
			groups.emplace_back(1, point);
			auto& group = groups.back();
			labels[point] = id;
			for (size_t i = 0; i < group.size(); ++i)
				visitNeighbors(group[i], [&](int next)
				{
					if (labels[next] < 0 && board[next] == board[point])
					{
						labels[next] = id;
						group.push_back(next);
					}
				});
		}

		std::vector<int> eyes(groups.size(), 0);
		for (int point = 0; point < Size * Size; ++point)
		{
			if (board[point])
				continue;
			int owner = -1, color = 0, neighbors = 0;
			bool sameOwner = true;
			visitNeighbors(point, [&](int next)
			{
				if (neighbors++ == 0)
				{
					owner = labels[next];
					color = board[next];
				}
				else if (labels[next] != owner)
					sameOwner = false;
			});
			if (!sameOwner || owner < 0)
				continue;

			int doubtfulCorners = 0;
			for (int dy : { -1, 1 })
				for (int dx : { -1, 1 })
				{
					const int x = point % Size + dx, y = point / Size + dy;
					if (x >= 0 && x < Size && y >= 0 && y < Size && board[y * Size + x] != color)
						++doubtfulCorners;
				}
			if (doubtfulCorners <= (neighbors == 4 ? 1 : 0))
				++eyes[owner];
		}

		std::vector<int> dead;
		for (size_t id = 0; id < groups.size(); ++id)
		{
			const auto& group = groups[id];
			int liberty = -1;
			bool atari = true;
			for (int stone : group)
				visitNeighbors(stone, [&](int next)
				{
					if (!board[next])
					{
						if (liberty >= 0 && liberty != next)
							atari = false;
						liberty = next;
					}
				});
			if (!atari || liberty < 0)
				continue;

			bool enclosed = true;
			auto checkBoundary = [&](int next)
			{
				if (labels[next] == static_cast<int>(id) || next == liberty)
					return;
				if (!board[next] || board[next] == board[group.front()] || eyes[labels[next]] < 2)
					enclosed = false;
			};
			for (int stone : group)
				visitNeighbors(stone, checkBoundary);
			visitNeighbors(liberty, checkBoundary);
			if (enclosed)
				dead.insert(dead.end(), group.begin(), group.end());
		}
		return dead;
	}
}

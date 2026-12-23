#include "StdAfx.h"
#include "BadukScoring.h"
#include "./Room.h"
#include "../Server/GSHub.h"


int  Room::FindPlayerPos(PLAYER_PTR Player)
{
	if (Player == NULL)
		return 0;

	ReadLockGuard lock(m_PlayerMapLock);
	int pos = 0;
	for (const auto& kv : m_PlayerMap)
	{
		const PLAYER_PTR& pPlayer = kv.second;
		if (pPlayer == NULL)
			continue;

		if (pPlayer->GetId() == Player->GetId())
		{
			return pos;
		}

		pos++;
	}

	return 0;
}

bool Room::FindPlayer(PLAYER_PTR Player)
{
	if (Player == NULL)
		return false;

	ReadLockGuard lock(m_PlayerMapLock);
	auto iter = m_PlayerMap.find(Player->GetId());
	return (iter != m_PlayerMap.end() && iter->second != NULL);
}

Room::Room(void) 
{
	InitializeCriticalSection(&m_PublicLock);

#pragma region OMOK_FEATURE
	for (int i = 0; i < ROWS; i++)
		for (int j = 0; j < COLS; j++)
			m_Board[i][j] = eTeam::None;

	m_State = State::Prepare;
	m_TurnIndex = 0;
	m_IsOmokGameRoom = false;
	m_IsBadukGameRoom = false;
	for (int i = 0; i < BADUK_SIZE; i++)
		for (int j = 0; j < BADUK_SIZE; j++)
			m_BadukBoard[i][j] = eTeam::None;
	m_BadukKoX = -1;
	m_BadukKoY = -1;
	m_BadukPassCount = 0;
	m_BadukBlackCaptures = 0;
	m_BadukWhiteCaptures = 0;
#pragma endregion OMOK_FEATURE
}

Room::~Room(void)
{
	m_MessageList.clear();

	DeleteCriticalSection(&m_PublicLock);
}

bool Room::RemovePlayer(PLAYER_PTR Player)
{
	PLAYER_PTR removed;
    bool callChanged = false;
	{
		WriteLockGuard lock(m_PlayerMapLock);
		auto iter = m_PlayerMap.find(Player->GetId());
		if (iter != m_PlayerMap.end())
		{
			removed = iter->second;
			m_PlayerMap.erase(iter);
            callChanged = callParticipants.erase(Player->GetId()) != 0;
            if (callChanged)
                ++callRevision;
		}
#pragma region OMOK_FEATURE
		m_OmokSeats.erase(std::remove(m_OmokSeats.begin(), m_OmokSeats.end(), Player->GetId()), m_OmokSeats.end());
#pragma endregion OMOK_FEATURE
	}
	Player->DelRoom(GetId());
    if (callChanged)
        PublishCallState();
	return FALSE;
}

bool Room::InsertPlayer(PLAYER_PTR Player)
{
	{
		WriteLockGuard lock(m_PlayerMapLock);
		m_PlayerMap[Player->GetId()] = Player;
#pragma region OMOK_FEATURE
		if (std::find(m_OmokSeats.begin(), m_OmokSeats.end(), Player->GetId()) == m_OmokSeats.end())
			m_OmokSeats.push_back(Player->GetId());
#pragma endregion OMOK_FEATURE
	}
	Player->SetRoom(GetId());
	return true;
}

void Room::SendNewUserInfo(PLAYER_PTR Player,int RoomNumber)
{
	if(Player == NULL)	return ;

	std::vector<PLAYER_PTR> players = GetPlayerSnapshot();
	if (players.empty())
		return;

	NEW_USER_IN_ROOM_NTY nty;

	RoomUserInfo *userinfo = nty.mutable_var_room_user();

	userinfo->set_var_index(Player->GetId());
	userinfo->set_var_name(Player->m_Account.GetName());
	userinfo->set_picture_uri(Player->m_Account.GetPicture_url());
	userinfo->set_var_room_number(RoomNumber);

	// 이전 코드와 같이 GetPair()로 세션을 찾는다
	size_t BufSize = nty.ByteSizeLong();
	std::vector<BYTE> Buffer(BufSize + 1);
	nty.SerializeToArray(&Buffer[0], (int)BufSize);

	for (const auto& pPlayer : players)
	{
		GSCLIENT_PTR pPair = SERVER.GetClient(pPlayer->GetPair());
		if (pPair != NULL && pPair->GetConnected() == TRUE)
		{
			pPair->GetTCPSocket()->WritePacket(nty.id(), 0, &Buffer[0], (DWORD)BufSize, pPlayer->GetFrontSid());
		}
	}
}

WORD Room::GetCurrPlayer()
{
	ReadLockGuard lock(m_PlayerMapLock);
	return static_cast<WORD>(m_PlayerMap.size());
}

void Room::SendToAll(WORD MainId, BYTE * Data, WORD Length)
{
	std::vector<PLAYER_PTR> players = GetPlayerSnapshot();
	for (const auto& pPlayer : players)
	{
		GSCLIENT_PTR pSession = SERVER.GetClient(pPlayer->GetPair());

		if (pSession)
			pSession->GetTCPSocket()->WritePacket(MainId, 0, Data, Length, pPlayer->GetFrontSid());
	}
}


VOID Room::GetMessageList(google::protobuf::RepeatedPtrField<RoomMessage>* List)
{
	// [LOCKFIX] m_MessageList(std::list)는 AddRoomMessage와 동시에 접근될 수 있음 (Front별 로직 스레드, DB 스레드)
	EnterCriticalSection(&m_PublicLock);

	// Reserve space for the packet header and return the newest messages in chronological order.
	constexpr size_t historyBudget = 2560 * 1024;
	size_t used = 0;
	auto first = m_MessageList.end();
	while (first != m_MessageList.begin())
	{
		auto previous = first;
		--previous;
		const size_t cost = previous->ByteSizeLong() + 8;
		if (cost > historyBudget - used)
			break;
		used += cost;
		first = previous;
	}
	for (auto it = first; it != m_MessageList.end(); ++it)
		List->Add()->CopyFrom(*it);

	LeaveCriticalSection(&m_PublicLock);
}

void  Room::AddRoomMessage(RoomMessage msg)
{
	EnterCriticalSection(&m_PublicLock);	// [LOCKFIX]

	if (m_MessageList.size() > 100)
		m_MessageList.pop_front();

	m_MessageList.push_back(msg);

	LeaveCriticalSection(&m_PublicLock);
}


bool Room::SetCallParticipation(PLAYER_PTR player, bool join, std::vector<PLAYER_PTR>& existingPeers)
{
    WriteLockGuard lock(m_PlayerMapLock);
    const auto id = player->GetId();
    const auto member = m_PlayerMap.find(id);
    if (member == m_PlayerMap.end() || member->second != player)
        return false;

    if (join)
    {
        constexpr size_t maxCallParticipants = 8;
        if (callParticipants.count(id) == 0 && callParticipants.size() >= maxCallParticipants)
            return false;
        if (callParticipants.insert(id).second)
        {
            ++callRevision;
            for (const auto peer : callParticipants)
            {
                const auto it = m_PlayerMap.find(peer);
                if (peer != id && it != m_PlayerMap.end() && it->second)
                    existingPeers.push_back(it->second);
            }
        }
    }
    else if (callParticipants.erase(id) != 0)
        ++callRevision;

    return true;
}

std::vector<PLAYER_PTR> Room::CallRecipients(PLAYER_PTR sender)
{
    std::vector<PLAYER_PTR> recipients;
    ReadLockGuard lock(m_PlayerMapLock);
    const auto id = sender->GetId();
    const auto member = m_PlayerMap.find(id);
    if (member == m_PlayerMap.end() || member->second != sender || callParticipants.count(id) == 0)
        return recipients;
    for (const auto peer : callParticipants)
    {
        const auto it = m_PlayerMap.find(peer);
        if (peer != id && it != m_PlayerMap.end() && it->second)
            recipients.push_back(it->second);
    }
    return recipients;
}

void Room::PublishCallState(PLAYER_PTR extra)
{
    ROOM_CALL_STATE state;
    state.set_var_room_id(GetId());
    state.set_var_code(Success);
    std::vector<PLAYER_PTR> recipients;
    {
        ReadLockGuard lock(m_PlayerMapLock);
        state.set_var_revision(callRevision);
        for (const auto id : callParticipants)
        {
            const auto it = m_PlayerMap.find(id);
            if (it == m_PlayerMap.end() || !it->second)
                continue;
            auto* info = state.add_var_participants();
            info->set_var_room_number(GetId());
            info->set_var_index(id);
            info->set_var_name(it->second->GetName());
            recipients.push_back(it->second);
        }
        if (extra && callParticipants.count(extra->GetId()) == 0)
            recipients.push_back(extra);
    }

    for (const auto& player : recipients)
    {
        state.set_var_self_player_id(player->GetId());
        const auto bytes = state.SerializeAsString();
        const auto session = SERVER.GetClient(player->GetFront());
        if (session && session->GetConnected())
            session->GetTCPSocket()->WritePacketNoneCompress(state.id(), 0,
                reinterpret_cast<const BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()), player->GetFrontSid());
    }
}

#pragma region OMOK_FEATURE
void Room::ClearBoard()
{
	EnterCriticalSection(&m_PublicLock);
	for (int i = 0; i < ROWS; i++)
		for (int j = 0; j < COLS; j++)
			m_Board[i][j] = eTeam::None;
	m_TurnIndex = 0;
	LeaveCriticalSection(&m_PublicLock);
}

bool Room::GetBoard(int x, int y, eTeam& _team)
{
	if (x < 0 || y < 0 || x >= COLS || y >= ROWS)
		return false;

	EnterCriticalSection(&m_PublicLock);
	_team = m_Board[y][x];
	LeaveCriticalSection(&m_PublicLock);
	return true;
}

void Room::UpdateBoard(int x, int y, eTeam team)
{
	if (x < 0 || y < 0 || x >= COLS || y >= ROWS)
		return;

	EnterCriticalSection(&m_PublicLock);
	m_Board[y][x] = team;
	LeaveCriticalSection(&m_PublicLock);
}

bool Room::CheckGameResultLocked(int _x, int _y, eTeam _stone) const
{
	int x = _x, y = _y, count = 0;
	while (x > 0 && m_Board[_y][x - 1] == _stone)
		x--;
	while (x < COLS && m_Board[_y][x++] == _stone)
		count++;
	if (count == 5)
		return true;

	x = _x; y = _y; count = 0;
	while (y > 0 && m_Board[y - 1][_x] == _stone)
		y--;
	while (y < ROWS && m_Board[y++][_x] == _stone)
		count++;
	if (count == 5)
		return true;

	x = _x; y = _y; count = 0;
	while (x > 0 && y > 0 && m_Board[y - 1][x - 1] == _stone)
	{
		y--;
		x--;
	}
	while (x < COLS && y < ROWS && m_Board[y++][x++] == _stone)
		count++;
	if (count == 5)
		return true;

	x = _x; y = _y; count = 0;
	while ((x + 1) < COLS && y > 0 && m_Board[y - 1][x + 1] == _stone)
	{
		x++;
		y--;
	}
	while (x >= 0 && y < ROWS && m_Board[y++][x--] == _stone)
		count++;

	return count == 5;
}

bool Room::CheckGameResult(int _x, int _y, eTeam _stone)
{
	if (_x < 0 || _y < 0 || _x >= COLS || _y >= ROWS)
		return false;

	EnterCriticalSection(&m_PublicLock);
	const bool won = CheckGameResultLocked(_x, _y, _stone);
	LeaveCriticalSection(&m_PublicLock);
	return won;
}

Room::OmokMoveResult Room::TryPlaceStone(DWORD playerId, int x, int y, eTeam team)
{
	if (x < 0 || y < 0 || x >= COLS || y >= ROWS)
		return OmokMoveResult::InvalidCell;

	EnterCriticalSection(&m_PublicLock);

	if (m_State != State::Game)
	{
		LeaveCriticalSection(&m_PublicLock);
		return OmokMoveResult::NotPlaying;
	}

	if (m_Board[y][x] != eTeam::None)
	{
		LeaveCriticalSection(&m_PublicLock);
		return OmokMoveResult::InvalidCell;
	}

	if (GetTurnPlayerId() != playerId)
	{
		LeaveCriticalSection(&m_PublicLock);
		return OmokMoveResult::NotYourTurn;
	}

	m_Board[y][x] = team;
	++m_TurnIndex;

	if (CheckGameResultLocked(x, y, team))
	{
		for (int i = 0; i < ROWS; i++)
			for (int j = 0; j < COLS; j++)
				m_Board[i][j] = eTeam::None;
		m_TurnIndex = 0;
		m_State = State::End;
		LeaveCriticalSection(&m_PublicLock);
		return OmokMoveResult::Won;
	}

	LeaveCriticalSection(&m_PublicLock);
	return OmokMoveResult::Placed;
}

void Room::SetState(State state)
{
	m_State = state;
}

State Room::GetState()
{
	return m_State;
}

PLAYER_PTR Room::GetOtherPlayer(DWORD INDEX)
{
	ReadLockGuard lock(m_PlayerMapLock);
	for (const auto& kv : m_PlayerMap)
	{
		if (kv.second == NULL)
			continue;
		if (kv.second->GetId() == INDEX)
			continue;
		return kv.second;
	}
	return PLAYER_PTR();
}

eTeam Room::GetTeamPlayer(DWORD INDEX)
{
	ReadLockGuard lock(m_PlayerMapLock);
	for (size_t pos = 0; pos < m_OmokSeats.size(); ++pos)
	{
		if (m_OmokSeats[pos] == INDEX)
			return (pos == 0) ? eTeam::BLACK : eTeam::WHITE;
	}
	return eTeam::None;
}

std::string Room::LevelConverter(int level)
{
	int o = 19 - level;
	if (o <= 0)
	{
		int l = std::abs(o) + 1;
		if (l >= 9)
			l = 9;
		return std::to_string(l) + "\xEB\x8B\xA8"; // 단
	}
	return std::to_string(o) + "\xEA\xB8\x89"; // 급
}

void Room::RecoardResult(PLAYER_PTR Winner, PLAYER_PTR Loser)
{
	if (Winner == NULL || Loser == NULL)
		return;

	GAME_RESULT_NTY result_nty;
	result_nty.set_var_code(Success);

	{
		Loser->m_Char[0].GetScore().IncLose();
		Loser->m_Char[0].UpdateScore(-POINT);

		result_nty.set_var_index_1(Loser->GetId());
		result_nty.set_var_level_1(Loser->m_Char[0].GetLevel());
		result_nty.set_var_level_point_1(Loser->m_Char[0].GetScore().GetScorePoint());

		const INT64 loserDbIndex = static_cast<INT64>(Loser->GetDBIndex());
		const int loserLevel = Loser->m_Char[0].GetLevel();
		const int loserScore = Loser->m_Char[0].GetScore().GetScorePoint();
		if (loserDbIndex > 0)
		{
			Hub::PostDB(MSG_TYPE_DB_1, [loserDbIndex, loserLevel, loserScore](MongoDB& db)
			{
				db.UpdaetPlayerScore(loserDbIndex, 0, 1, 0, loserLevel, loserScore);
			});
		}
	}

	{
		result_nty.set_var_index(Winner->GetId());
		result_nty.set_var_name(Winner->GetName());

		eTeam color = GetTeamPlayer(Winner->GetId());
		result_nty.set_var_color(color);

		Winner->m_Char[0].GetScore().IncWin();
		Winner->m_Char[0].UpdateScore(POINT);

		result_nty.set_var_index_2(Winner->GetId());
		result_nty.set_var_level_2(Winner->m_Char[0].GetLevel());
		result_nty.set_var_level_point_2(Winner->m_Char[0].GetScore().GetScorePoint());

		const INT64 winnerDbIndex = static_cast<INT64>(Winner->GetDBIndex());
		const int winnerLevel = Winner->m_Char[0].GetLevel();
		const int winnerScore = Winner->m_Char[0].GetScore().GetScorePoint();
		if (winnerDbIndex > 0)
		{
			Hub::PostDB(MSG_TYPE_DB_1, [winnerDbIndex, winnerLevel, winnerScore](MongoDB& db)
			{
				db.UpdaetPlayerScore(winnerDbIndex, 1, 0, 0, winnerLevel, winnerScore);
			});
		}
	}

	SendToAll(result_nty);
}

void Room::SET_X_Y_COLOR(byte X, byte Y, byte COLOR, int& FLAG)
{
	FLAG = X & 0xFF;

	int temp = Y & 0xFF;
	temp = temp << 8;
	FLAG = FLAG | temp;

	int _color = FLAG >> 16;
	_color = _color | COLOR;
	_color = _color << 16;
	FLAG = FLAG | _color;
}

bool Room::Get_X_Y_COLOR(byte& X, byte& Y, byte& Color, int FLAG)
{
	X = static_cast<byte>(FLAG & 0xFF);
	Y = static_cast<byte>((FLAG >> 8) & 0xFF);
	Color = static_cast<byte>((FLAG >> 16) & 0x01);
	return true;
}

DWORD Room::GetTurnPlayerId()
{
	ReadLockGuard lock(m_PlayerMapLock);
	if (m_OmokSeats.empty())
		return static_cast<DWORD>(-1);

	const size_t turn = static_cast<size_t>(m_TurnIndex) % m_OmokSeats.size();
	return m_OmokSeats[turn];
}

void Room::IncTurnPlayerId()
{
	m_TurnIndex++;
}

void Room::ClearBadukBoard()
{
	EnterCriticalSection(&m_PublicLock);
	for (int i = 0; i < BADUK_SIZE; i++)
		for (int j = 0; j < BADUK_SIZE; j++)
			m_BadukBoard[i][j] = eTeam::None;
	m_BadukKoX = -1;
	m_BadukKoY = -1;
	m_BadukPassCount = 0;
	m_BadukBlackCaptures = 0;
	m_BadukWhiteCaptures = 0;
	m_TurnIndex = 0;
	LeaveCriticalSection(&m_PublicLock);
}

Room::BadukMoveResult Room::TryPlaceBadukStone(DWORD playerId, int x, int y, eTeam team, bool isPass,
	std::vector<int>& outCapturedPos, int& outBlackCaptures, int& outWhiteCaptures)
{
	outCapturedPos.clear();
	EnterCriticalSection(&m_PublicLock);

	if (m_State != State::Game || !m_IsBadukGameRoom)
	{
		LeaveCriticalSection(&m_PublicLock);
		return BadukMoveResult::NotPlaying;
	}

	if (GetTurnPlayerId() != playerId)
	{
		LeaveCriticalSection(&m_PublicLock);
		return BadukMoveResult::NotYourTurn;
	}

	if (isPass)
	{
		m_BadukKoX = -1;
		m_BadukKoY = -1;
		++m_BadukPassCount;
		++m_TurnIndex;
		outBlackCaptures = m_BadukBlackCaptures;
		outWhiteCaptures = m_BadukWhiteCaptures;
		if (m_BadukPassCount >= 2)
		{
			m_State = State::End;
			LeaveCriticalSection(&m_PublicLock);
			return BadukMoveResult::BothPassed;
		}
		LeaveCriticalSection(&m_PublicLock);
		return BadukMoveResult::Passed;
	}

	if (x < 0 || y < 0 || x >= BADUK_SIZE || y >= BADUK_SIZE || m_BadukBoard[y][x] != eTeam::None)
	{
		LeaveCriticalSection(&m_PublicLock);
		return BadukMoveResult::InvalidCell;
	}

	if (x == m_BadukKoX && y == m_BadukKoY)
	{
		LeaveCriticalSection(&m_PublicLock);
		return BadukMoveResult::KoViolation;
	}

	const eTeam opp = (team == eTeam::BLACK) ? eTeam::WHITE : eTeam::BLACK;
	m_BadukBoard[y][x] = team;

	auto collectGroup = [&](int sx, int sy, eTeam color, std::vector<std::pair<int, int>>& group, int& liberties)
	{
		group.clear();
		liberties = 0;
		bool visited[BADUK_SIZE][BADUK_SIZE] = {};
		bool libVisited[BADUK_SIZE][BADUK_SIZE] = {};
		std::vector<std::pair<int, int>> stack;
		stack.emplace_back(sx, sy);
		visited[sy][sx] = true;
		const int dx[4] = { 1, -1, 0, 0 };
		const int dy[4] = { 0, 0, 1, -1 };

		while (!stack.empty())
		{
			auto cur = stack.back();
			stack.pop_back();
			group.push_back(cur);

			for (int d = 0; d < 4; ++d)
			{
				int nx = cur.first + dx[d];
				int ny = cur.second + dy[d];
				if (nx < 0 || ny < 0 || nx >= BADUK_SIZE || ny >= BADUK_SIZE)
					continue;
				if (m_BadukBoard[ny][nx] == eTeam::None)
				{
					if (!libVisited[ny][nx])
					{
						libVisited[ny][nx] = true;
						++liberties;
					}
				}
				else if (m_BadukBoard[ny][nx] == color && !visited[ny][nx])
				{
					visited[ny][nx] = true;
					stack.emplace_back(nx, ny);
				}
			}
		}
	};

	const int dx[4] = { 1, -1, 0, 0 };
	const int dy[4] = { 0, 0, 1, -1 };
	std::vector<std::pair<int, int>> group;
	int liberties = 0;

	// Capture adjacent opponent groups with 0 liberties
	for (int d = 0; d < 4; ++d)
	{
		int nx = x + dx[d];
		int ny = y + dy[d];
		if (nx < 0 || ny < 0 || nx >= BADUK_SIZE || ny >= BADUK_SIZE)
			continue;
		if (m_BadukBoard[ny][nx] == opp)
		{
			collectGroup(nx, ny, opp, group, liberties);
			if (liberties == 0)
			{
				for (const auto& pt : group)
				{
					m_BadukBoard[pt.second][pt.first] = eTeam::None;
					outCapturedPos.push_back(pt.second * BADUK_SIZE + pt.first);
				}
			}
		}
	}

	// Check suicide for placed group
	collectGroup(x, y, team, group, liberties);
	if (liberties == 0 && outCapturedPos.empty())
	{
		m_BadukBoard[y][x] = eTeam::None;
		LeaveCriticalSection(&m_PublicLock);
		return BadukMoveResult::Suicide;
	}

	// Ko detection: single stone placed, single stone captured, placed group has size 1 and 1 liberty
	if (outCapturedPos.size() == 1 && group.size() == 1 && liberties == 1)
	{
		const int capPos = outCapturedPos[0];
		m_BadukKoX = capPos % BADUK_SIZE;
		m_BadukKoY = capPos / BADUK_SIZE;
	}
	else
	{
		m_BadukKoX = -1;
		m_BadukKoY = -1;
	}

	if (team == eTeam::BLACK)
		m_BadukBlackCaptures += static_cast<int>(outCapturedPos.size());
	else
		m_BadukWhiteCaptures += static_cast<int>(outCapturedPos.size());

	m_BadukPassCount = 0;
	++m_TurnIndex;
	outBlackCaptures = m_BadukBlackCaptures;
	outWhiteCaptures = m_BadukWhiteCaptures;

	LeaveCriticalSection(&m_PublicLock);
	return BadukMoveResult::Placed;
}

bool Room::CopyBadukForSpectator(std::string& board, bool& ended, int& blackCaptures, int& whiteCaptures)
{
	if (!IsBadukGameRoom())
		return false;

	board.resize(BADUK_SIZE * BADUK_SIZE);
	EnterCriticalSection(&m_PublicLock);
	ended = m_State != State::Game;
	blackCaptures = m_BadukBlackCaptures;
	whiteCaptures = m_BadukWhiteCaptures;
	for (int y = 0; y < BADUK_SIZE; ++y)
		for (int x = 0; x < BADUK_SIZE; ++x)
		{
			const auto stone = m_BadukBoard[y][x];
			board[y * BADUK_SIZE + x] = stone == eTeam::BLACK ? 1 : stone == eTeam::WHITE ? 2 : 0;
		}
	LeaveCriticalSection(&m_PublicLock);
	return true;
}

void Room::ComputeBadukScore(float& outBlackScore, float& outWhiteScore, std::vector<int>& deadPositions)
{
	EnterCriticalSection(&m_PublicLock);
	eTeam scoredBoard[BADUK_SIZE][BADUK_SIZE];
	std::array<int, BADUK_SIZE * BADUK_SIZE> position{};
	for (int y = 0; y < BADUK_SIZE; ++y)
		for (int x = 0; x < BADUK_SIZE; ++x)
		{
			const auto stone = m_BadukBoard[y][x];
			scoredBoard[y][x] = stone;
			position[y * BADUK_SIZE + x] = stone == eTeam::BLACK ? 1 : stone == eTeam::WHITE ? 2 : 0;
		}

	deadPositions = BadukScoring::FindDeadStones<BADUK_SIZE>(position);
	int blackPrisoners = m_BadukBlackCaptures;
	int whitePrisoners = m_BadukWhiteCaptures;
	for (int point : deadPositions)
	{
		auto& stone = scoredBoard[point / BADUK_SIZE][point % BADUK_SIZE];
		if (stone == eTeam::BLACK)
			++whitePrisoners;
		else
			++blackPrisoners;
		stone = eTeam::None;
	}

	int blackTerritory = 0;
	int whiteTerritory = 0;
	bool visited[BADUK_SIZE][BADUK_SIZE] = {};
	const int dx[4] = { 1, -1, 0, 0 };
	const int dy[4] = { 0, 0, 1, -1 };

	for (int y = 0; y < BADUK_SIZE; ++y)
	{
		for (int x = 0; x < BADUK_SIZE; ++x)
		{
			if (scoredBoard[y][x] != eTeam::None || visited[y][x])
				continue;

			int regionCount = 0;
			bool touchesBlack = false;
			bool touchesWhite = false;
			std::vector<std::pair<int, int>> stack;
			stack.emplace_back(x, y);
			visited[y][x] = true;

			while (!stack.empty())
			{
				auto cur = stack.back();
				stack.pop_back();
				++regionCount;

				for (int d = 0; d < 4; ++d)
				{
					int nx = cur.first + dx[d];
					int ny = cur.second + dy[d];
					if (nx < 0 || ny < 0 || nx >= BADUK_SIZE || ny >= BADUK_SIZE)
						continue;
					if (scoredBoard[ny][nx] == eTeam::BLACK)
						touchesBlack = true;
					else if (scoredBoard[ny][nx] == eTeam::WHITE)
						touchesWhite = true;
					else if (!visited[ny][nx])
					{
						visited[ny][nx] = true;
						stack.emplace_back(nx, ny);
					}
				}
			}

			if (touchesBlack && !touchesWhite)
				blackTerritory += regionCount;
			else if (touchesWhite && !touchesBlack)
				whiteTerritory += regionCount;
		}
	}

	outBlackScore = static_cast<float>(blackTerritory + blackPrisoners);
	outWhiteScore = static_cast<float>(whiteTerritory + whitePrisoners) + 6.5f;
	LeaveCriticalSection(&m_PublicLock);
}
#pragma endregion OMOK_FEATURE


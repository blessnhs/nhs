#include "StdAfx.h"
#include "PacketRegistry.h"

// =====================================================================
// 오목 게임 패킷: MATCH / CANCEL_MATCH / RANK / CHECK_NICKNAME / OMOK_MOVE
// =====================================================================

using namespace google;

#pragma region OMOK_FEATURE
// 1:1 매칭 요청 (오목 / 바둑)
HUB_PACKET(MATCH_REQ)
{
	const GameType gameType = req.var_game_type();

	// 이미 게임 방(오목/바둑)에 입장해 있거나 매칭 큐에 있으면 무시
	for (DWORD roomId : pPlayer->GetRoom())
	{
		ROOM_PTR existing = ROOMS_OF(pPlayer).Search(roomId);
		if (existing != NULL && (existing->IsOmokGameRoom() || existing->IsBadukGameRoom()))
			return;
	}

	if (ROOMS_OF(pPlayer).IsExistMatchMap(pPlayer, GameType::GameOmok) || ROOMS_OF(pPlayer).IsExistMatchMap(pPlayer, GameType::GameBaduk))
		return;

	MATCH_RES res;
	res.set_var_code(Success);
	REPLY(res);

	while (PLAYER_PTR opponent = ROOMS_OF(pPlayer).PopMatchOpponent(pPlayer, gameType))
	{
		if (ROOMS_OF(pPlayer).CreateMatchRoom(opponent, pPlayer, gameType))
			return;
	}

	// 대기 큐에 유효한 상대가 없으면 등록
	ROOMS_OF(pPlayer).AddMatchMap(pPlayer, gameType);
}

// 매칭 취소
HUB_PACKET(CANCEL_MATCH_REQ)
{
	ROOMS_OF(pPlayer).DelMatchMap(pPlayer);

	CANCEL_MATCH_RES res;
	REPLY(res);
}

// 랭킹 조회
HUB_PACKET(RANK_REQ)
{
	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid](MongoDB& db)
	{
		RANK_RES res;
		if (Client == NULL || !Client->GetConnected())
			return;

		auto list = db.RequestRank(100);
		for (const auto& r : list)
		{
			if (r.win == 0)
				continue;

			auto* rank = res.add_var_rank_list();
			rank->set_var_rank(r.rank);
			rank->set_var_level(r.level);
			rank->set_var_win(r.win);
			rank->set_var_lose(r.lose);
			rank->set_var_draw(r.draw);
			rank->set_var_index(r.index);
			rank->set_var_name(r.name);
			rank->set_var_pic_uri(r.picUri);
			rank->set_var_contry(r.country);
		}

		res.set_var_code(Success);
		REPLY(res);
	});
}

// 닉네임 중복 확인 및 변경
HUB_PACKET(CHECK_NICKNAME_REQ)
{
	if (req.var_name().empty() || req.var_name().size() >= 20)
		return;

	std::string nick = req.var_name();
	const INT64 dbIndex = static_cast<INT64>(pPlayer->GetDBIndex());
	if (dbIndex <= 0)
	{
		CHECK_NICKNAME_RES res;
		res.set_var_code(DataBaseError);
		res.set_var_name(nick);
		REPLY(res);
		return;
	}

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, pPlayer, dbIndex, nick = std::move(nick)](MongoDB& db)
	{
		bool ok = db.IsExistNickName(nick, dbIndex);
		if (ok && pPlayer != NULL)
		{
			pPlayer->SetName(nick);
			std::string nickCopy = nick;
			pPlayer->m_Char[0].SetName(nickCopy);
		}

		CHECK_NICKNAME_RES res;
		res.set_var_code(ok ? ErrorCode::Success : ErrorCode::DataBaseError);
		res.set_var_name(nick);
		REPLY(res);
	});
}

// 오목 착수
HUB_PACKET(OMOK_MOVE_REQ)
{
	int roomNumber = req.var_room_number();
	if (roomNumber <= 0)
	{
		for (DWORD rid : pPlayer->GetRoom())
		{
			ROOM_PTR candidate = ROOMS_OF(pPlayer).Search(rid);
			if (candidate != NULL && candidate->IsOmokGameRoom())
			{
				roomNumber = static_cast<int>(rid);
				break;
			}
		}
	}

	ROOM_PTR pPtr = ROOMS_OF(pPlayer).Search(roomNumber);
	if (pPtr == NULL || !pPtr->IsOmokGameRoom() || !pPtr->FindPlayer(pPlayer) || pPtr->GetState() != State::Game)
		return;

	const eTeam team_color = pPtr->GetTeamPlayer(pPlayer->GetId());
	if (team_color != eTeam::WHITE && team_color != eTeam::BLACK)
		return;

	byte x = 0, y = 0, ignoredColor = 0;
	if (req.has_var_message_int() && !req.has_var_x() && !req.has_var_y())
	{
		pPtr->Get_X_Y_COLOR(x, y, ignoredColor, req.var_message_int());
	}
	else
	{
		if (req.var_x() < 0 || req.var_x() >= COLS || req.var_y() < 0 || req.var_y() >= ROWS)
		{
			OMOK_MOVE_RES errRes;
			errRes.set_var_code(SystemError);
			errRes.set_var_room_number(pPtr->GetId());
			errRes.set_var_player_id(pPlayer->GetId());
			REPLY(errRes);
			return;
		}
		x = static_cast<byte>(req.var_x());
		y = static_cast<byte>(req.var_y());
	}

	const byte serverColor = (team_color == eTeam::WHITE) ? 0 : 1;
	int packedFlag = 0;
	pPtr->SET_X_Y_COLOR(x, y, serverColor, packedFlag);

	OMOK_MOVE_RES res;
	res.set_var_room_number(pPtr->GetId());
	res.set_var_x(x);
	res.set_var_y(y);
	res.set_var_color(serverColor);
	res.set_var_message_int(packedFlag);
	res.set_var_player_id(pPlayer->GetId());

	const auto moveResult = pPtr->TryPlaceStone(pPlayer->GetId(), x, y, team_color);
	if (moveResult == Room::OmokMoveResult::InvalidCell)
	{
		res.set_var_code(SystemError);
		REPLY(res);
		return;
	}
	if (moveResult != Room::OmokMoveResult::Placed && moveResult != Room::OmokMoveResult::Won)
		return;

	res.set_var_code(Success);
	pPtr->SendToAll(res);

	if (moveResult == Room::OmokMoveResult::Won)
	{
		auto OppPlayer = pPtr->GetOtherPlayer(pPlayer->GetId());
		if (OppPlayer != NULL)
		{
			pPtr->RecoardResult(pPlayer, OppPlayer);
		}
	}
}

// 바둑 착수 / 패스
HUB_PACKET(BADUK_MOVE_REQ)
{
	int roomNumber = req.var_room_number();
	if (roomNumber <= 0)
	{
		for (DWORD rid : pPlayer->GetRoom())
		{
			ROOM_PTR candidate = ROOMS_OF(pPlayer).Search(rid);
			if (candidate != NULL && candidate->IsBadukGameRoom())
			{
				roomNumber = static_cast<int>(rid);
				break;
			}
		}
	}

	ROOM_PTR pPtr = ROOMS_OF(pPlayer).Search(roomNumber);
	if (pPtr == NULL || !pPtr->IsBadukGameRoom() || !pPtr->FindPlayer(pPlayer) || pPtr->GetState() != State::Game)
		return;

	const eTeam team_color = pPtr->GetTeamPlayer(pPlayer->GetId());
	if (team_color != eTeam::WHITE && team_color != eTeam::BLACK)
		return;

	const int serverColor = (team_color == eTeam::WHITE) ? 0 : 1;
	std::vector<int> capturedPos;
	int blackCaps = 0, whiteCaps = 0;

	const auto result = pPtr->TryPlaceBadukStone(
		pPlayer->GetId(),
		req.var_x(),
		req.var_y(),
		team_color,
		req.var_pass(),
		capturedPos,
		blackCaps,
		whiteCaps);

	BADUK_MOVE_RES res;
	res.set_var_room_number(pPtr->GetId());
	res.set_var_x(req.var_x());
	res.set_var_y(req.var_y());
	res.set_var_color(serverColor);
	res.set_var_pass(req.var_pass());
	res.set_var_black_captures(blackCaps);
	res.set_var_white_captures(whiteCaps);
	res.set_var_player_id(pPlayer->GetId());

	if (result == Room::BadukMoveResult::InvalidCell ||
		result == Room::BadukMoveResult::Suicide ||
		result == Room::BadukMoveResult::KoViolation)
	{
		res.set_var_code(SystemError);
		REPLY(res);
		return;
	}

	if (result == Room::BadukMoveResult::NotPlaying || result == Room::BadukMoveResult::NotYourTurn)
		return;

	for (int pos : capturedPos)
		res.add_var_captured_pos(pos);

	res.set_var_code(Success);
	pPtr->SendToAll(res);

	if (result == Room::BadukMoveResult::BothPassed)
	{
		float blackScore = 0.0f, whiteScore = 0.0f;
		std::vector<int> deadPositions;
		pPtr->ComputeBadukScore(blackScore, whiteScore, deadPositions);

		auto OppPlayer = pPtr->GetOtherPlayer(pPlayer->GetId());
		PLAYER_PTR winner = pPlayer;
		PLAYER_PTR loser = OppPlayer;
		if (OppPlayer != NULL)
		{
			const bool blackWins = blackScore > whiteScore;
			const eTeam winnerTeam = blackWins ? eTeam::BLACK : eTeam::WHITE;
			if (pPtr->GetTeamPlayer(OppPlayer->GetId()) == winnerTeam)
			{
				winner = OppPlayer;
				loser = pPlayer;
			}
		}

		BADUK_FINISH_NTY finish;
		finish.set_var_room_number(pPtr->GetId());
		finish.set_var_black_score(blackScore);
		finish.set_var_white_score(whiteScore);
		for (int pos : deadPositions)
			finish.add_var_dead_pos(pos);
		if (winner != NULL)
		{
			finish.set_var_winner_index(winner->GetId());
			finish.set_var_winner_name(winner->GetName());
		}
		pPtr->SendToAll(finish);
		if (loser != NULL)
			pPtr->RecoardResult(winner, loser);
	}
}

// 내 급수 조회
HUB_PACKET(MY_GRADE_REQ)
{
	const INT64 dbIndex = static_cast<INT64>(pPlayer->GetDBIndex());
	if (dbIndex <= 0)
	{
		MY_GRADE_RES res;
		res.set_var_code(DataBaseError);
		REPLY(res);
		return;
	}

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, pPlayer, dbIndex](MongoDB& db)
	{
		int rank = 0, score = 0, win = 0, lose = 0, draw = 0, level = 0;
		std::string name;
		bool ok = db.GetOmokStats(dbIndex, rank, score, win, lose, draw, level, name);

		const int calcLevel = Character::CalcLevelFromWins(win);
		const int nextReq = (calcLevel < MAX_LEVEL)
			? Character::WinsRequiredForLevel(calcLevel + 1)
			: Character::WinsRequiredForLevel(MAX_LEVEL);

		if (pPlayer != NULL)
		{
			pPlayer->m_Char[0].GetScore().SetScore(rank, score, win, lose, draw);
			pPlayer->m_Char[0].SetLevel(calcLevel);
		}

		MY_GRADE_RES res;
		res.set_var_code(ok ? ErrorCode::Success : ErrorCode::DataBaseError);
		res.set_var_level(calcLevel);
		res.set_var_win(win);
		res.set_var_lose(lose);
		res.set_var_draw(draw);
		res.set_var_score(score);
		res.set_var_rank(rank);
		res.set_var_next_win_req(nextReq);
		REPLY(res);
	});
}
#pragma endregion OMOK_FEATURE

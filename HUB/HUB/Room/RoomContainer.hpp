
template<template<class T> class CreationPolicy> bool RoomContainer<CreationPolicy>::Add(ROOM_PTR &pObj, PLAYER_PTR player)
{
	WriteLockGuard lock(m_RoomMapLock);
	auto result = m_RoomMap.emplace(pObj->GetId(), pObj);
	return result.second;
}

template<template<class T> class CreationPolicy> bool RoomContainer<CreationPolicy>::Del(ROOM_PTR &pObj, PLAYER_PTR player)
{
	ROOM_PTR removed;
	{
		WriteLockGuard lock(m_RoomMapLock);
		auto iter = m_RoomMap.find(pObj->GetId());
		if (iter == m_RoomMap.end())
			return false;

		removed = iter->second;
		m_RoomMap.erase(iter);
	}
	return true;
}


template<template<class T> class CreationPolicy> bool RoomContainer<CreationPolicy>::Add2(ROOM_PTR& pObj)
{
	WriteLockGuard lock(m_RoomMapLock);
	auto result = m_RoomMap.emplace(pObj->GetId(), pObj);
	return result.second;
}

template<template<class T> class CreationPolicy> bool RoomContainer<CreationPolicy>::Del2(ROOM_PTR& pObj)
{
	ROOM_PTR removed;
	{
		WriteLockGuard lock(m_RoomMapLock);
		auto iter = m_RoomMap.find(pObj->GetId());
		if (iter == m_RoomMap.end())
			return false;

		removed = iter->second;
		m_RoomMap.erase(iter);
	}
	return true;
}


template<template<class T> class CreationPolicy> ROOM_PTR RoomContainer<CreationPolicy>::Search(INT64 Id)
{
	ReadLockGuard lock(m_RoomMapLock);
	auto iter = m_RoomMap.find(static_cast<DWORD>(Id));

	if (iter == m_RoomMap.end())
	{
		return ROOM_PTR();
	}
	return iter->second;
}

template<template<class T> class CreationPolicy> ROOM_PTR RoomContainer<CreationPolicy>::SearchByGameType(WORD Type)
{
	std::vector<ROOM_PTR> rooms;
	{
		ReadLockGuard lock(m_RoomMapLock);
		rooms.reserve(m_RoomMap.size());
		for (const auto& kv : m_RoomMap)
		{
			if (kv.second != NULL)
				rooms.push_back(kv.second);
		}
	}

	for (const auto& room : rooms)
	{
		if (room->m_Stock.GameType == Type)
		{
			if (room->GetCurrPlayer() < room->m_Stock.MAX_PLAYER)
			{
				return room;
			}
		}
	}

	return ROOM_PTR();
}


template<template<class T> class CreationPolicy> ROOM_PTR RoomContainer<CreationPolicy>::Create()
{
	// [LOCKFIX] 이전: m_PublicLock으로 감쌌지만 팩토리(GSCreator)는 자체 락이 있고 id는 atomic이라 락이 필요 없었다.
	//           SetId(intAtomic) 후 fetch_add(1) 두 단계를 fetch_add 한 번으로 합침 (반환값은 증가 전 값 = 이전과 같은 id)
	static atomic<int> intAtomic = 1;

	ROOM_PTR PTR =  CreationPolicy<ROOM>().Create();

	PTR->SetId(intAtomic.fetch_add(1));

	return PTR;
}

template<template<class T> class CreationPolicy> ROOM_PTR RoomContainer<CreationPolicy>::Create(int room_id,string name)
{
	// [LOCKFIX] 락 불필요 (지역 객체만 다룸)
	ROOM_PTR PTR = CreationPolicy<ROOM>().Create();

	PTR->SetId(room_id);
	PTR->m_Stock.Name = name;

	return PTR;
}

template<template<class T> class CreationPolicy> VOID RoomContainer<CreationPolicy>::GetRoomList(google::protobuf::RepeatedPtrField<RoomInfo2>*List)
{
	std::vector<ROOM_PTR> rooms;
	{
		ReadLockGuard lock(m_RoomMapLock);
		rooms.reserve(m_RoomMap.size());
		for (const auto& kv : m_RoomMap)
		{
			if (kv.second != NULL)
				rooms.push_back(kv.second);
		}
	}

	const int max_count = 10;
	int currcount = 0;

	for (const auto& room : rooms)
	{
		if (currcount > max_count)
			break;

		RoomInfo2* info = List->Add();
		info->mutable_var_name()->assign(room->m_Stock.Name);
		info->set_var_id(room->GetId());
		info->set_var_current_count(room->GetCurrPlayer());
		info->set_var_max_count(-1);
		info->set_can_watch_baduk(room->IsBadukGameRoom() && room->GetState() == State::Game);

		currcount++;
	}
}

template<template<class T> class CreationPolicy> void RoomContainer<CreationPolicy>::Print()
{
	std::vector<ROOM_PTR> rooms;
	{
		ReadLockGuard lock(m_RoomMapLock);
		rooms.reserve(m_RoomMap.size());
		for (const auto& kv : m_RoomMap)
		{
			if (kv.second != NULL)
				rooms.push_back(kv.second);
		}
	}

	for (const auto& room : rooms)
	{
		printf("id :%d  name : %s count : %d\n", room->GetId(), room->m_Stock.Name.c_str(), room->GetCurrPlayer());
	}
}

template<template<class T> class CreationPolicy> int RoomContainer<CreationPolicy>::Count()
{
	ReadLockGuard lock(m_RoomMapLock);
	return static_cast<int>(m_RoomMap.size());
}

template<template<class T> class CreationPolicy> std::unordered_map<DWORD, ROOM_PTR> RoomContainer<CreationPolicy>::GetRoomMap()
{
	ReadLockGuard lock(m_RoomMapLock);
	return m_RoomMap;
}
template<template<class T> class CreationPolicy> void RoomContainer<CreationPolicy>::LeaveRoomPlayer(PLAYER_PTR pPlayer,int room_number, bool isdelete)
{
	LEAVE_ROOM_RES res;

	ROOM_PTR RoomPtr = Search(room_number);
	if (RoomPtr != NULL)
	{
		if (RoomPtr->FindPlayer(pPlayer) == TRUE)
		{
#pragma region OMOK_FEATURE
			if ((RoomPtr->IsOmokGameRoom() || RoomPtr->IsBadukGameRoom()) && RoomPtr->GetState() == State::Game && RoomPtr->GetCurrPlayer() > 1)
			{
				RoomPtr->SetState(State::End);
				auto OppPlayer = RoomPtr->GetOtherPlayer(pPlayer->GetId());
				if (OppPlayer != NULL)
				{
					RoomPtr->RecoardResult(OppPlayer, pPlayer);
				}
			}
#pragma endregion OMOK_FEATURE

			res.set_var_index(pPlayer->GetId());
			res.set_var_code(Success);
			res.set_var_room_number(RoomPtr->GetId());
			res.set_var_name(pPlayer->GetName());

			RoomPtr->SendToAll(res);

			RoomPtr->RemovePlayer(pPlayer);

			if (RoomPtr->GetCurrPlayer() == 0 && (isdelete == true
#pragma region OMOK_FEATURE
				|| RoomPtr->IsOmokGameRoom() || RoomPtr->IsBadukGameRoom()
#pragma endregion OMOK_FEATURE
				))
				Del(RoomPtr, pPlayer);
		}

#pragma region OMOK_FEATURE
		pPlayer->m_Char[0].SetAllComplete(FALSE);
		pPlayer->m_Char[0].SetReady(FALSE);
#pragma endregion OMOK_FEATURE
	}
}

#pragma region OMOK_FEATURE
template<template<class T> class CreationPolicy> void RoomContainer<CreationPolicy>::AddMatchMap(PLAYER_PTR player, GameType gameType)
{
	if (player == NULL)
		return;

	WriteLockGuard lock(m_MatchMapLock);
	if (gameType == GameType::GameBaduk)
		m_BadukMatchMap[player->GetId()] = player;
	else
		m_MatchMap[player->GetId()] = player;
}

template<template<class T> class CreationPolicy> bool RoomContainer<CreationPolicy>::IsExistMatchMap(PLAYER_PTR player, GameType gameType)
{
	if (player == NULL)
		return false;

	ReadLockGuard lock(m_MatchMapLock);
	const auto& map = (gameType == GameType::GameBaduk) ? m_BadukMatchMap : m_MatchMap;
	auto iter = map.find(player->GetId());
	return (iter != map.end() && iter->second != NULL);
}

template<template<class T> class CreationPolicy> void RoomContainer<CreationPolicy>::DelMatchMap(PLAYER_PTR player)
{
	if (player == NULL)
		return;

	WriteLockGuard lock(m_MatchMapLock);
	m_MatchMap.erase(player->GetId());
	m_BadukMatchMap.erase(player->GetId());
}

template<template<class T> class CreationPolicy> PLAYER_PTR RoomContainer<CreationPolicy>::PopMatchOpponent(PLAYER_PTR requester, GameType gameType)
{
	if (requester == NULL)
		return PLAYER_PTR();

	WriteLockGuard lock(m_MatchMapLock);
	auto& map = (gameType == GameType::GameBaduk) ? m_BadukMatchMap : m_MatchMap;
	const int reqLevel = requester->m_Char[0].GetLevel();

	auto bestIter = map.end();
	int bestDiff = INT_MAX;

	for (auto iter = map.begin(); iter != map.end(); )
	{
		PLAYER_PTR candidate = iter->second;
		if (candidate == NULL || candidate->GetPair() == ULONG_MAX)
		{
			iter = map.erase(iter);
			continue;
		}
		if (iter->first == requester->GetId())
		{
			++iter;
			continue;
		}

		GSCLIENT_PTR session = SERVER.GetClient(candidate->GetFront());
		if (!session || !session->GetConnected())
		{
			iter = map.erase(iter);
			continue;
		}

		bool inGameRoom = false;
		for (DWORD rid : candidate->GetRoom())
		{
			ROOM_PTR r = Search(rid);
			if (r != NULL && (r->IsOmokGameRoom() || r->IsBadukGameRoom()))
			{
				inGameRoom = true;
				break;
			}
		}
		if (inGameRoom)
		{
			iter = map.erase(iter);
			continue;
		}

		int diff = std::abs(candidate->m_Char[0].GetLevel() - reqLevel);
		if (diff < bestDiff)
		{
			bestDiff = diff;
			bestIter = iter;
			if (diff == 0)
				break;
		}
		++iter;
	}

	if (bestIter != map.end())
	{
		PLAYER_PTR matched = bestIter->second;
		map.erase(bestIter);
		return matched;
	}
	return PLAYER_PTR();
}

template<template<class T> class CreationPolicy> BOOL RoomContainer<CreationPolicy>::CreateMatchRoom(PLAYER_PTR target1, PLAYER_PTR target2, GameType gameType)
{
	if (target1 == NULL || target2 == NULL)
		return FALSE;

	GSCLIENT_PTR pSession1 = SERVER.GetClient(target1->GetFront());
	if (!pSession1 || !pSession1->GetConnected())
		return FALSE;

	GSCLIENT_PTR pSession2 = SERVER.GetClient(target2->GetFront());
	if (!pSession2 || !pSession2->GetConnected())
		return FALSE;

	ROOM_PTR RoomPtr = Create();
	if (gameType == GameType::GameBaduk)
		RoomPtr->SetBadukGameRoom(true);
	else
		RoomPtr->SetOmokGameRoom(true);
	RoomPtr->m_Stock.Name = target1->GetName() + " " + RoomPtr->LevelConverter(target1->m_Char[0].GetLevel())
		+ "  VS  " + target2->GetName() + " " + RoomPtr->LevelConverter(target2->m_Char[0].GetLevel());
	RoomPtr->m_Stock.MAX_PLAYER = 2;

	Add(RoomPtr, target1);
	RoomPtr->InsertPlayer(target1);
	RoomPtr->SetState(State::Prepare);

	CREATE_ROOM_RES room_res;
	room_res.set_var_room_id(RoomPtr->GetId());
	room_res.set_var_name(RoomPtr->m_Stock.Name);
	room_res.set_var_game_type(gameType);
	SEND_PROTO_BUFFER(room_res, pSession1, target1->GetFrontSid())

	RoomPtr->InsertPlayer(target2);

	ENTER_ROOM_RES enter_res;
	enter_res.set_var_room_id(RoomPtr->GetId());
	enter_res.set_var_name(RoomPtr->m_Stock.Name.c_str());
	enter_res.set_var_game_type(gameType);
	SEND_PROTO_BUFFER(enter_res, pSession2, target2->GetFrontSid())

	RoomPtr->SetState(State::Game);

	DelMatchMap(target1);
	DelMatchMap(target2);

	// 1p에게는 2p유저 정보 전송
	{
		NEW_USER_IN_ROOM_NTY nty;
		nty.set_var_type(1);
		RoomUserInfo* userinfo = nty.mutable_var_room_user();
		userinfo->set_var_index(target2->GetId());
		userinfo->set_var_name(target2->GetName());
		userinfo->set_picture_uri(target2->m_Account.GetPicture_url());
		userinfo->set_var_room_number(RoomPtr->GetId());
		SEND_PROTO_BUFFER(nty, pSession1, target1->GetFrontSid())
	}

	// 2p에게는 1p유저 정보 전송
	{
		NEW_USER_IN_ROOM_NTY nty;
		nty.set_var_type(1);
		RoomUserInfo* userinfo = nty.mutable_var_room_user();
		userinfo->set_var_index(target1->GetId());
		userinfo->set_var_name(target1->GetName());
		userinfo->set_picture_uri(target1->m_Account.GetPicture_url());
		userinfo->set_var_room_number(RoomPtr->GetId());
		SEND_PROTO_BUFFER(nty, pSession2, target2->GetFrontSid())
	}

	return TRUE;
}
#pragma endregion OMOK_FEATURE


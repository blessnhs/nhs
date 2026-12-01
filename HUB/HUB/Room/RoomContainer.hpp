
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

			res.set_var_index(pPlayer->GetId());
			res.set_var_code(Success);
			res.set_var_room_number(RoomPtr->GetId());
			res.mutable_var_name()->assign(pPlayer->m_Account.GetName());

			RoomPtr->SendToAll(res);

			RoomPtr->RemovePlayer(pPlayer);

			if (RoomPtr->GetCurrPlayer() == 0 && isdelete == true)
				Del(RoomPtr, pPlayer);
		}

	}
}

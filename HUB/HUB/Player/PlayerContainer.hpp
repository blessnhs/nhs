#include "../Server/GSHub.h"
#include "../Room/RoomContainer.h"

class GSCLIENT;

template<template<class T> class CreationPolicy> PlayerContainer<CreationPolicy>::PlayerContainer()
{
}
template<template<class T> class CreationPolicy> PlayerContainer<CreationPolicy>::~PlayerContainer()
{
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::Add2(PlayerPtr& pObj)
{
	WriteLockGuard lock(m_PlayerMapLock);
	m_PlayerMap[pObj->GetId()] = pObj;
	return true;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::Del2(PlayerPtr& pObj)
{
	PlayerPtr removed;
	{
		WriteLockGuard lock(m_PlayerMapLock);
		auto iter = m_PlayerMap.find(pObj->GetId());
		if (iter == m_PlayerMap.end())
			return false;

		removed = iter->second;
		m_PlayerMap.erase(iter);
	}
	return true;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::Add(PlayerPtr &pObj)
{
	DWORD id = GetIncId();
	pObj->SetId(id);

	WriteLockGuard lock(m_PlayerMapLock);
	m_PlayerMap[pObj->GetId()] = pObj;
	return true;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::Del(PlayerPtr &pObj)
{
	PlayerPtr removed;
	{
		WriteLockGuard lock(m_PlayerMapLock);
		auto iter = m_PlayerMap.find(pObj->GetId());
		if (iter == m_PlayerMap.end())
			return false;

		removed = iter->second;
		m_PlayerMap.erase(iter);
	}
	return true;
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::DelPlayerByFrontId(DWORD FrontId)
{
	std::vector<PlayerPtr> removedPlayers;
	{
		std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
		for (auto iter = m_PendingLoginMap.begin(); iter != m_PendingLoginMap.end(); )
		{
			if (iter->second.FrontId == FrontId)
				iter = m_PendingLoginMap.erase(iter);
			else
				++iter;
		}

		WriteLockGuard lock(m_PlayerMapLock);
		for (auto iter = m_PlayerMap.begin(); iter != m_PlayerMap.end(); )
		{
			if (iter->second != NULL && iter->second->GetFront() == FrontId)
			{
				removedPlayers.push_back(iter->second);
				iter = m_PlayerMap.erase(iter);
			}
			else
			{
				++iter;
			}
		}
	}

	for (const auto& player : removedPlayers)
	{
		CleanupPlayer(player, MSG_TYPE_DB_1);
	}
}

template<template<class T> class CreationPolicy> uint64_t PlayerContainer<CreationPolicy>::BeginPendingLogin(DWORD frontSid, DWORD frontId)
{
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	if (m_PendingLoginMap.find(frontSid) != m_PendingLoginMap.end())
		return 0;

	{
		ReadLockGuard lock(m_PlayerMapLock);
		for (const auto& kv : m_PlayerMap)
		{
			if (kv.second != NULL && kv.second->GetFrontSid() == frontSid)
				return 0;
		}
	}

	const uint64_t gen = m_NextLoginGen.fetch_add(1, std::memory_order_relaxed);
	m_PendingLoginMap[frontSid] = PendingLoginInfo{ gen, frontId };
	return gen;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::IsPendingLoginActive(DWORD frontSid, uint64_t gen)
{
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	auto iter = m_PendingLoginMap.find(frontSid);
	return iter != m_PendingLoginMap.end() && iter->second.Gen == gen;
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::CancelPendingLogin(DWORD frontSid, uint64_t gen)
{
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	auto iter = m_PendingLoginMap.find(frontSid);
	if (iter != m_PendingLoginMap.end() && iter->second.Gen == gen)
		m_PendingLoginMap.erase(iter);
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::CommitPendingLogin(DWORD frontSid, uint64_t gen, PlayerPtr& pNewPlayer, PlayerPtr& outDuplicateByMachine)
{
	outDuplicateByMachine.reset();
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	auto pendingIter = m_PendingLoginMap.find(frontSid);
	if (pendingIter == m_PendingLoginMap.end() || pendingIter->second.Gen != gen)
		return false;

	m_PendingLoginMap.erase(pendingIter);

	const std::string& machineId = pNewPlayer->GetMachineId();
	WriteLockGuard lock(m_PlayerMapLock);
	if (!machineId.empty())
	{
		for (auto iter = m_PlayerMap.begin(); iter != m_PlayerMap.end(); )
		{
			if (iter->second != NULL && iter->second->GetMachineId() == machineId)
			{
				outDuplicateByMachine = iter->second;
				iter = m_PlayerMap.erase(iter);
				break;
			}
			++iter;
		}
	}

	DWORD id = GetIncId();
	pNewPlayer->SetId(id);
	m_PlayerMap[pNewPlayer->GetId()] = pNewPlayer;
	return true;
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::ReplacePlayer(DWORD frontSid, PlayerPtr& pNewPlayer, std::vector<PlayerPtr>& outReplaced)
{
	outReplaced.clear();
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	m_PendingLoginMap.erase(frontSid);

	const std::string& machineId = pNewPlayer->GetMachineId();
	WriteLockGuard lock(m_PlayerMapLock);
	for (auto iter = m_PlayerMap.begin(); iter != m_PlayerMap.end(); )
	{
		const PlayerPtr& existing = iter->second;
		const bool matchSid = (existing != NULL && existing->GetFrontSid() == frontSid);
		const bool matchMachine = (existing != NULL && !machineId.empty() && existing->GetMachineId() == machineId);
		if (matchSid || matchMachine)
		{
			outReplaced.push_back(existing);
			iter = m_PlayerMap.erase(iter);
		}
		else
		{
			++iter;
		}
	}

	DWORD id = GetIncId();
	pNewPlayer->SetId(id);
	m_PlayerMap[pNewPlayer->GetId()] = pNewPlayer;
}

template<template<class T> class CreationPolicy> std::vector<PlayerPtr> PlayerContainer<CreationPolicy>::LogoutByFrontSid(DWORD frontSid)
{
	std::vector<PlayerPtr> removedPlayers;
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	m_PendingLoginMap.erase(frontSid);

	WriteLockGuard lock(m_PlayerMapLock);
	for (auto iter = m_PlayerMap.begin(); iter != m_PlayerMap.end(); )
	{
		if (iter->second != NULL && iter->second->GetFrontSid() == frontSid)
		{
			removedPlayers.push_back(iter->second);
			iter = m_PlayerMap.erase(iter);
		}
		else
		{
			++iter;
		}
	}

	return removedPlayers;
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::CleanupPlayer(const PlayerPtr& pPlayer, int dbQueueType)
{
	if (pPlayer == NULL)
		return;

	pPlayer->SetPair(ULONG_MAX);

	std::set<DWORD> rooms = pPlayer->GetRoom();
	for (auto roomId : rooms)
	{
		ROOMMGR.LeaveRoomPlayer(pPlayer, static_cast<int>(roomId));
	}

	const INT64 dbIndex = static_cast<INT64>(pPlayer->GetDBIndex());
	const INT64 userId = pPlayer->GetId();
	std::string userName = pPlayer->GetName();

	Hub::PostDB(dbQueueType, [pPlayer, dbIndex, userId,
		userName = std::move(userName),
		rooms = std::move(rooms)](MongoDB& db)
	{
		if (dbIndex > 0)
			db.ProcedureUserLogout(dbIndex);

		for (auto roomId : rooms)
		{
			const int ret = db.LeaveRoom(static_cast<int>(roomId), userId, userName);
			if (ret == 1)
			{
				ROOM_PTR roomPtr = ROOMMGR.Search(roomId);
				if (roomPtr != NULL && roomPtr->GetCurrPlayer() == 0)
					ROOMMGR.Del(roomPtr, pPlayer);
			}
		}
	});
}

template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::Search(DWORD FrontId, DWORD FrontSid)
{
	ReadLockGuard lock(m_PlayerMapLock);
	for (const auto& kv : m_PlayerMap)
	{
		const PlayerPtr& player = kv.second;
		if (player == NULL)
			continue;

		if (player->GetFront() == FrontId && player->GetFrontSid() == FrontSid)
		{
			return player;
		}
	}

	return PlayerPtr();
}

template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::SearchByFrontSid(DWORD FrontSid)
{
	ReadLockGuard lock(m_PlayerMapLock);
	for (const auto& kv : m_PlayerMap)
	{
		const PlayerPtr& player = kv.second;
		if (player == NULL)
			continue;

		if (player->GetFrontSid() == FrontSid)
		{
			return player;
		}
	}

	return PlayerPtr();
}


template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::Search(INT64 Id)
{
	ReadLockGuard lock(m_PlayerMapLock);
	auto iter = m_PlayerMap.find(Id);

	if (iter == m_PlayerMap.end())
	{
		return PlayerPtr();
	}

	return iter->second;
}

template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::SearchBySocketId(DWORD Id)
{
	ReadLockGuard lock(m_PlayerMapLock);
	for (const auto& kv : m_PlayerMap)
	{
		const PlayerPtr& pPlayer = kv.second;
		if (pPlayer == NULL)
			continue;

		if (pPlayer->GetPair() == Id)
		{
			return pPlayer;
		}
	}

	return PlayerPtr();
}

template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::SearchByMachineId(string Id)
{
	ReadLockGuard lock(m_PlayerMapLock);
	for (const auto& kv : m_PlayerMap)
	{
		const PlayerPtr& pPlayer = kv.second;
		if (pPlayer == NULL)
			continue;

		if (pPlayer->GetMachineId() == Id)
		{
			return pPlayer;
		}
	}

	return PlayerPtr();
}


template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>:: Search(string flatformid)
{
	ReadLockGuard lock(m_PlayerMapLock);
	for (const auto& kv : m_PlayerMap)
	{
		const PlayerPtr& pPlayer = kv.second;
		if (pPlayer == NULL)
			continue;

		if (pPlayer->m_Account.GetFlatformId() == flatformid)
		{
			return pPlayer;
		}
	}
	
	return PlayerPtr();
}

template<template<class T> class CreationPolicy> int PlayerContainer<CreationPolicy>::Count()
{
	ReadLockGuard lock(m_PlayerMapLock);
	return static_cast<int>(m_PlayerMap.size());
}
template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::Create()
{
	return CreationPolicy<Player>().Create();
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::CheckUserList()
{
	std::vector<PlayerPtr> players;
	{
		ReadLockGuard lock(m_PlayerMapLock);
		players.reserve(m_PlayerMap.size());
		for (const auto& kv : m_PlayerMap)
		{
			if (kv.second != NULL)
				players.push_back(kv.second);
		}
	}

	for (auto& pPlayer : players)
	{
		DWORD SessionId = pPlayer->GetPair();

		const DWORD aliveTime = pPlayer->m_AliveTime.load(std::memory_order_relaxed);
		const DWORD CurrentTick = GetTickCount();

		//5분보다 크다
		if (CurrentTick - aliveTime > 1000u * 60 * 5)
		{
			BLOG("Player Client %lld AliveTime Check \n", pPlayer->GetId());

			const DWORD frontSid = pPlayer->GetFrontSid();
			if (PLAYERMGR.Del(pPlayer))
			{
				CleanupPlayer(pPlayer, MSG_TYPE_DB_1);

				//로그아웃 날린다.
				GSCLIENT_PTR pSession = SERVER.GetClient(SessionId);
				if (pSession != NULL)
				{
					CLIENT_KICK kick;
					SEND_PROTO_BUFFER( kick, pSession, frontSid)
				}
			}

			continue;
		}

		//미아가 된 player들
		GSCLIENT_PTR pSession = SERVER.GetClient(SessionId);
		if (pSession == NULL)
		{
			BLOG("Player Client %lld Session mia\n",pPlayer->GetId());

			if (PLAYERMGR.Del(pPlayer))
			{
				CleanupPlayer(pPlayer, MSG_TYPE_DB_1);
			}
		}
		
	}
}


template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::Print()
{
	std::vector<PlayerPtr> players;
	{
		ReadLockGuard lock(m_PlayerMapLock);
		players.reserve(m_PlayerMap.size());
		for (const auto& kv : m_PlayerMap)
		{
			if (kv.second != NULL)
				players.push_back(kv.second);
		}
	}

	for (const auto& pPlayer : players)
	{
		printf("%s\n", pPlayer->m_Account.GetName().c_str());
	}

	printf("\nasocket count %d\n", SERVER.GetClientMgr().GetActiveSocketCount());

	printf("Total Count %d\n", static_cast<int>(players.size()));
}

template<template<class T> class CreationPolicy> template<class TYPE> void PlayerContainer<CreationPolicy>::BroadCast(TYPE MSG, INT64 INDEX)
{
	std::vector<PlayerPtr> players;
	{
		ReadLockGuard lock(m_PlayerMapLock);
		players.reserve(m_PlayerMap.size());
		for (const auto& kv : m_PlayerMap)
		{
			if (kv.second != NULL)
				players.push_back(kv.second);
		}
	}

	for (const auto& pPlayer : players)
	{
		if (pPlayer->GetDBIndex() == INDEX)
		{
			auto pPair = SERVER.GetClient(pPlayer->GetPair());
			if (pPair != NULL)
			{
				SEND_PROTO_BUFFER(MSG, pPair, pPlayer->GetFrontSid())
			}
		}
	}
}


template<template<class T> class CreationPolicy> template<class TYPE> void PlayerContainer<CreationPolicy>::BroadCast(TYPE MSG)
{
	std::vector<PlayerPtr> players;
	{
		ReadLockGuard lock(m_PlayerMapLock);
		players.reserve(m_PlayerMap.size());
		for (const auto& kv : m_PlayerMap)
		{
			if (kv.second != NULL)
				players.push_back(kv.second);
		}
	}

	for (const auto& pPlayer : players)
	{
		GSCLIENT_PTR pPair = SERVER.GetClient(pPlayer->GetPair());
		if (pPair != NULL)
		{
			SEND_PROTO_BUFFER(MSG, pPair, pPlayer->GetFrontSid())
		}
	}
}

template<template<class T> class CreationPolicy>  VOID PlayerContainer<CreationPolicy>::OnResponse(LPVOID Data)
{

}



template<template<class T> class CreationPolicy>  VOID PlayerContainer<CreationPolicy>::Disconnect(PlayerPtr pPlayer)
{
	if (pPlayer != NULL && PLAYERMGR.Del(pPlayer))
	{
		CleanupPlayer(pPlayer, MSG_TYPE_DB_1);
	}
}


template<template<class T> class CreationPolicy>  VOID PlayerContainer<CreationPolicy>::Disconnect(GSCLIENT_PTR pSession)
{
	if (pSession == NULL)
		return;

	PlayerPtr pPlayer = PLAYERMGR.Search(pSession->GetPair());
	if (pPlayer != NULL && PLAYERMGR.Del(pPlayer))
	{
		CleanupPlayer(pPlayer, pSession->GetMyDBTP());
	}
}
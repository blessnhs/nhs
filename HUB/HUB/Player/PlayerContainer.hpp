#include "../Server/GSHub.h"
#include "../Room/RoomContainer.h"
#include "../Channel/Channel.h"

class GSCLIENT;

template<template<class T> class CreationPolicy> PlayerContainer<CreationPolicy>::PlayerContainer()
{
}
template<template<class T> class CreationPolicy> PlayerContainer<CreationPolicy>::~PlayerContainer()
{
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::EraseIndexesLocked(const PlayerPtr& player)
{
	const auto session = m_PlayerBySession.find(FrontSessionKey(player->GetFront(), player->GetFrontSid()));
	if (session != m_PlayerBySession.end() && session->second == player)
		m_PlayerBySession.erase(session);

	const auto machine = m_PlayerByMachine.find(MachineKey(player->GetChannel(), player->GetMachineId()));
	if (machine != m_PlayerByMachine.end() && machine->second == player)
		m_PlayerByMachine.erase(machine);

	const auto channel = m_PlayersByChannel.find(player->GetChannel());
	if (channel != m_PlayersByChannel.end())
	{
		const auto member = channel->second.find(player->GetId());
		if (member != channel->second.end() && member->second == player)
			channel->second.erase(member);
	}
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::InsertLocked(const PlayerPtr& player)
{
	const auto existing = m_PlayerMap.find(player->GetId());
	if (existing != m_PlayerMap.end())
		EraseIndexesLocked(existing->second);
	m_PlayerMap[player->GetId()] = player;
	if (player->GetFront() && player->GetFrontSid())
		m_PlayerBySession[FrontSessionKey(player->GetFront(), player->GetFrontSid())] = player;
	if (!player->GetMachineId().empty())
		m_PlayerByMachine[MachineKey(player->GetChannel(), player->GetMachineId())] = player;
	m_PlayersByChannel[player->GetChannel()][player->GetId()] = player;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::Add2(PlayerPtr& pObj)
{
	WriteLockGuard lock(m_PlayerMapLock);
	InsertLocked(pObj);
	return true;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::Del2(PlayerPtr& pObj)
{
	PlayerPtr removed;
	{
		WriteLockGuard lock(m_PlayerMapLock);
		auto iter = m_PlayerMap.find(pObj->GetId());
		if (iter == m_PlayerMap.end() || iter->second != pObj)
			return false;

		removed = iter->second;
		EraseIndexesLocked(removed);
		m_PlayerMap.erase(iter);
	}
	return true;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::Add(PlayerPtr &pObj)
{
	DWORD id = GetIncId();
	pObj->SetId(id);

	WriteLockGuard lock(m_PlayerMapLock);
	InsertLocked(pObj);
	return true;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::Del(PlayerPtr &pObj)
{
	PlayerPtr removed;
	{
		WriteLockGuard lock(m_PlayerMapLock);
		auto iter = m_PlayerMap.find(pObj->GetId());
		if (iter == m_PlayerMap.end() || iter->second != pObj)
			return false;

		removed = iter->second;
		EraseIndexesLocked(removed);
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
				EraseIndexesLocked(iter->second);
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
	if (m_PendingLoginMap.find(FrontSessionKey(frontId, frontSid)) != m_PendingLoginMap.end())
		return 0;

	{
		ReadLockGuard lock(m_PlayerMapLock);
		if (m_PlayerBySession.count(FrontSessionKey(frontId, frontSid)))
			return 0;
	}

	const uint64_t gen = m_NextLoginGen.fetch_add(1, std::memory_order_relaxed);
	m_PendingLoginMap[FrontSessionKey(frontId, frontSid)] = PendingLoginInfo{ gen, frontId };
	return gen;
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::IsPendingLoginActive(DWORD frontId, DWORD frontSid, uint64_t gen)
{
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	auto iter = m_PendingLoginMap.find(FrontSessionKey(frontId, frontSid));
	return iter != m_PendingLoginMap.end() && iter->second.Gen == gen;
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::CancelPendingLogin(DWORD frontId, DWORD frontSid, uint64_t gen)
{
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	auto iter = m_PendingLoginMap.find(FrontSessionKey(frontId, frontSid));
	if (iter != m_PendingLoginMap.end() && iter->second.Gen == gen)
		m_PendingLoginMap.erase(iter);
}

template<template<class T> class CreationPolicy> bool PlayerContainer<CreationPolicy>::CommitPendingLogin(DWORD frontId, DWORD frontSid, uint64_t gen, PlayerPtr& pNewPlayer, PlayerPtr& outDuplicateByMachine)
{
	outDuplicateByMachine.reset();
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	auto pendingIter = m_PendingLoginMap.find(FrontSessionKey(frontId, frontSid));
	if (pendingIter == m_PendingLoginMap.end() || pendingIter->second.Gen != gen)
		return false;

	m_PendingLoginMap.erase(pendingIter);

	const std::string machineKey = MachineKey(pNewPlayer->GetChannel(), pNewPlayer->GetMachineId());
	WriteLockGuard lock(m_PlayerMapLock);
	const auto duplicate = m_PlayerByMachine.find(machineKey);
	if (duplicate != m_PlayerByMachine.end())
	{
		outDuplicateByMachine = duplicate->second;
		EraseIndexesLocked(outDuplicateByMachine);
		m_PlayerMap.erase(outDuplicateByMachine->GetId());
	}

	DWORD id = GetIncId();
	pNewPlayer->SetId(id);
	InsertLocked(pNewPlayer);
	return true;
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::ReplacePlayer(DWORD frontSid, PlayerPtr& pNewPlayer, std::vector<PlayerPtr>& outReplaced)
{
	outReplaced.clear();
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	const auto key = FrontSessionKey(pNewPlayer->GetFront(), frontSid);
	m_PendingLoginMap.erase(key);

	WriteLockGuard lock(m_PlayerMapLock);
	const auto session = m_PlayerBySession.find(key);
	if (session != m_PlayerBySession.end())
	{
		outReplaced.push_back(session->second);
		EraseIndexesLocked(outReplaced.back());
		m_PlayerMap.erase(outReplaced.back()->GetId());
	}

	const auto machine = m_PlayerByMachine.find(MachineKey(pNewPlayer->GetChannel(), pNewPlayer->GetMachineId()));
	if (machine != m_PlayerByMachine.end())
	{
		outReplaced.push_back(machine->second);
		EraseIndexesLocked(outReplaced.back());
		m_PlayerMap.erase(outReplaced.back()->GetId());
	}

	DWORD id = GetIncId();
	pNewPlayer->SetId(id);
	InsertLocked(pNewPlayer);
}

template<template<class T> class CreationPolicy> std::vector<PlayerPtr> PlayerContainer<CreationPolicy>::LogoutByFrontSid(DWORD frontId, DWORD frontSid)
{
	std::vector<PlayerPtr> removedPlayers;
	std::lock_guard<std::mutex> pendingLock(m_PendingLoginLock);
	const auto key = FrontSessionKey(frontId, frontSid);
	m_PendingLoginMap.erase(key);

	WriteLockGuard lock(m_PlayerMapLock);
	const auto session = m_PlayerBySession.find(key);
	if (session != m_PlayerBySession.end())
	{
		removedPlayers.push_back(session->second);
		EraseIndexesLocked(removedPlayers.back());
		m_PlayerMap.erase(removedPlayers.back()->GetId());
	}

	return removedPlayers;
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::CleanupPlayer(const PlayerPtr& pPlayer, int dbQueueType)
{
	if (pPlayer == NULL)
		return;

	pPlayer->SetPair(ULONG_MAX);
	auto& channelRooms = ROOMS_OF(pPlayer);
#pragma region OMOK_FEATURE
	channelRooms.DelMatchMap(pPlayer);
#pragma endregion OMOK_FEATURE

	std::set<DWORD> rooms;	// DB 에서도 나가야 하는 방 (매칭 방은 DB 에 없음)
	for (auto roomId : pPlayer->GetRoom())
	{
		const ROOM_PTR room = channelRooms.Search(roomId);
		if (room == NULL || !room->IsMatchRoom())
			rooms.insert(roomId);
		channelRooms.LeaveRoomPlayer(pPlayer, static_cast<int>(roomId));
	}

	const INT64 dbIndex = static_cast<INT64>(pPlayer->GetDBIndex());
	const INT64 userId = pPlayer->GetId();
	std::string userName = pPlayer->GetName();

	Hub::PostDB(dbQueueType, [pPlayer, &channelRooms, dbIndex, userId,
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
				ROOM_PTR roomPtr = channelRooms.Search(roomId);
				if (roomPtr != NULL && roomPtr->GetCurrPlayer() == 0)
					channelRooms.Del(roomPtr, pPlayer);
			}
		}
	});
}

template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::Search(DWORD FrontId, DWORD FrontSid)
{
	ReadLockGuard lock(m_PlayerMapLock);
	const auto iter = m_PlayerBySession.find(FrontSessionKey(FrontId, FrontSid));
	return iter != m_PlayerBySession.end() ? iter->second : PlayerPtr();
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

template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::SearchByMachineId(DWORD channel, const std::string& Id)
{
	ReadLockGuard lock(m_PlayerMapLock);
	const auto iter = m_PlayerByMachine.find(MachineKey(channel, Id));
	return iter != m_PlayerByMachine.end() ? iter->second : PlayerPtr();
}

template<template<class T> class CreationPolicy> PlayerPtr PlayerContainer<CreationPolicy>::SearchInChannel(DWORD channel, INT64 Id)
{
	const PlayerPtr player = Search(Id);
	return player != NULL && player->GetChannel() == channel ? player : PlayerPtr();
}

template<template<class T> class CreationPolicy> std::vector<PlayerPtr> PlayerContainer<CreationPolicy>::ChannelPlayers(DWORD channel)
{
	std::vector<PlayerPtr> players;
	ReadLockGuard lock(m_PlayerMapLock);
	const auto members = m_PlayersByChannel.find(channel);
	if (members == m_PlayersByChannel.end())
		return players;

	players.reserve(members->second.size());
	for (const auto& kv : members->second)
		players.push_back(kv.second);
	return players;
}

template<template<class T> class CreationPolicy> int PlayerContainer<CreationPolicy>::CountInChannel(DWORD channel)
{
	ReadLockGuard lock(m_PlayerMapLock);
	const auto members = m_PlayersByChannel.find(channel);
	return members != m_PlayersByChannel.end() ? static_cast<int>(members->second.size()) : 0;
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

template<template<class T> class CreationPolicy> template<class TYPE> void PlayerContainer<CreationPolicy>::BroadCast(TYPE MSG, INT64 INDEX, DWORD channel)
{
	for (const auto& pPlayer : ChannelPlayers(channel))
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

template<template<class T> class CreationPolicy> template<class TYPE> void PlayerContainer<CreationPolicy>::BroadCastByEmails(
	TYPE MSG, const std::vector<std::string>& emails, DWORD channel)
{
	if (emails.empty())
		return;

	auto toLower = [](const std::string& s) {
		std::string out = s;
		for (char& c : out)
			if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
		return out;
	};

	std::set<std::string> emailSet;
	for (const auto& e : emails)
		if (!e.empty())
			emailSet.insert(toLower(e));
	if (emailSet.empty())
		return;

	for (const auto& pPlayer : ChannelPlayers(channel))
	{
		if (pPlayer->m_Email.empty() || emailSet.count(toLower(pPlayer->m_Email)) == 0)
			continue;

		auto pPair = SERVER.GetClient(pPlayer->GetPair());
		if (pPair != NULL)
		{
			SEND_PROTO_BUFFER(MSG, pPair, pPlayer->GetFrontSid())
		}
	}
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::UpdateAccountPurchases(
	INT64 INDEX, const std::list<std::string>& activePurchases, const std::string& packageName, const std::string& productId)
{
	std::vector<PlayerPtr> targets;
	{
		ReadLockGuard lock(m_PlayerMapLock);
		for (const auto& kv : m_PlayerMap)
		{
			if (kv.second != NULL && kv.second->GetDBIndex() == INDEX)
				targets.push_back(kv.second);
		}
	}

	for (const auto& pPlayer : targets)
	{
		pPlayer->SetPurchaseList(activePurchases);
		auto pPair = SERVER.GetClient(pPlayer->GetPair());
		if (pPair != NULL)
		{
			VERIFY_PURCHASE_RES res;
			res.set_var_code(ErrorCode::Success);
			res.set_var_package_name(packageName);
			res.set_var_purchase_id(productId);
			res.set_var_is_premium(pPlayer->IsPremium());
			res.set_var_max_cameras(pPlayer->GetMaxCameras());
			res.set_var_max_stream_minutes(pPlayer->GetMaxStreamMinutes());
			SEND_PROTO_BUFFER(res, pPair, pPlayer->GetFrontSid())
		}
	}
}

template<template<class T> class CreationPolicy> void PlayerContainer<CreationPolicy>::KickAccountSessions(
	INT64 INDEX, INT64 excludePlayerId, int dbQueueType)
{
	std::vector<PlayerPtr> targets;
	{
		ReadLockGuard lock(m_PlayerMapLock);
		for (const auto& kv : m_PlayerMap)
		{
			if (kv.second != NULL && kv.second->GetDBIndex() == INDEX && kv.second->GetId() != excludePlayerId)
				targets.push_back(kv.second);
		}
	}

	for (auto& pPlayer : targets)
	{
		const DWORD frontId = pPlayer->GetFront();
		const DWORD frontSid = pPlayer->GetFrontSid();
		if (Del(pPlayer))
		{
			CleanupPlayer(pPlayer, dbQueueType);
			GSCLIENT_PTR pPair = SERVER.GetClient(frontId);
			if (pPair != NULL)
			{
				CLIENT_KICK kick;
				SEND_PROTO_BUFFER(kick, pPair, frontSid)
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
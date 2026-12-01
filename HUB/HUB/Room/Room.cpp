#include "StdAfx.h"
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
}

Room::~Room(void)
{
	m_MessageList.clear();

	DeleteCriticalSection(&m_PublicLock);
}

bool Room::RemovePlayer(PLAYER_PTR Player)
{
	PLAYER_PTR removed;
	{
		WriteLockGuard lock(m_PlayerMapLock);
		auto iter = m_PlayerMap.find(Player->GetId());
		if (iter != m_PlayerMap.end())
		{
			removed = iter->second;
			m_PlayerMap.erase(iter);
		}
	}
	Player->DelRoom(GetId());
	return FALSE;
}

bool Room::InsertPlayer(PLAYER_PTR Player)
{
	{
		WriteLockGuard lock(m_PlayerMapLock);
		m_PlayerMap[Player->GetId()] = Player;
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

	for each (auto& msg in m_MessageList)
	{
		RoomMessage* info = List->Add();
		info->mutable_var_name()->assign(msg.var_name());

		info->set_var_message(msg.var_message());
		info->set_var_message_int(msg.var_message_int());
		info->set_var_time(msg.var_time());
	}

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

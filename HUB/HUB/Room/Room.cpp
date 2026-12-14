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

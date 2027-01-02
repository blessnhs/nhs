#include "StdAfx.h"
#include "Channel.h"
#include "CHANNEL.pb.h"
#include <algorithm>

namespace
{
	std::string LowerAscii(std::string text)
	{
		for (char& c : text)
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c - 'A' + 'a');
		return text;
	}
}

PlayerPtr Channel::FindPlayer(INT64 playerId) const
{
	return PLAYERMGR.SearchInChannel(m_Id, playerId);
}

PlayerPtr Channel::FindPlayerByMachineId(const std::string& machineId) const
{
	return PLAYERMGR.SearchByMachineId(m_Id, machineId);
}

int Channel::PlayerCount() const
{
	return PLAYERMGR.CountInChannel(m_Id);
}

std::vector<PlayerPtr> Channel::VisiblePlayers(const PlayerPtr& viewer, const std::string& keyword) const
{
	const std::string needle = LowerAscii(keyword);
	std::vector<PlayerPtr> players = PLAYERMGR.ChannelPlayers(m_Id);
	players.erase(std::remove_if(players.begin(), players.end(), [&](const PlayerPtr& player)
	{
		if (!m_PublicUsers && player->GetDBIndex() != viewer->GetDBIndex())
			return true;
		return !needle.empty() && LowerAscii(player->GetName()).find(needle) == std::string::npos;
	}), players.end());

	std::sort(players.begin(), players.end(),
		[](const PlayerPtr& a, const PlayerPtr& b) { return a->GetId() < b->GetId(); });
	return players;
}

// 새 게임(앱)을 추가할 때: CHANNEL.proto 의 CHANNEL_ID 에 번호를 추가하고 여기에 한 줄 등록한다.
ChannelContainer::ChannelContainer()
{
	m_Channels.push_back(std::make_unique<Channel>(ChannelOmok, "OMOK", true));
	m_Channels.push_back(std::make_unique<Channel>(ChannelCca, "CCA", false));
	m_Channels.push_back(std::make_unique<Channel>(ChannelGwpm, "GWPM", true));
	m_Channels.push_back(std::make_unique<Channel>(ChannelSafe, "SAFE", false));
	m_Channels.push_back(std::make_unique<Channel>(ChannelQuiz, "QUIZ", false));
}

Channel* ChannelContainer::Search(DWORD channelId) const
{
	for (const auto& channel : m_Channels)
		if (channel->GetId() == channelId)
			return channel.get();
	return nullptr;
}

Channel& ChannelContainer::Of(const PlayerPtr& player) const
{
	Channel* channel = Search(player->GetChannel());
	return channel ? *channel : *m_Channels.front();
}

void ChannelContainer::SelectSession(DWORD frontId, DWORD frontSid, DWORD channelId)
{
	std::lock_guard<std::mutex> lock(m_SessionLock);
	m_SessionChannel[frontId][frontSid] = channelId;
}

Channel* ChannelContainer::SessionChannel(DWORD frontId, DWORD frontSid)
{
	DWORD channelId = INI.DefaultChannel;
	{
		std::lock_guard<std::mutex> lock(m_SessionLock);
		const auto front = m_SessionChannel.find(frontId);
		if (front != m_SessionChannel.end())
		{
			const auto session = front->second.find(frontSid);
			if (session != front->second.end())
				channelId = session->second;
		}
	}
	return Search(channelId);
}

void ChannelContainer::EraseSession(DWORD frontId, DWORD frontSid)
{
	std::lock_guard<std::mutex> lock(m_SessionLock);
	const auto front = m_SessionChannel.find(frontId);
	if (front == m_SessionChannel.end())
		return;
	front->second.erase(frontSid);
	if (front->second.empty())
		m_SessionChannel.erase(front);
}

void ChannelContainer::EraseFront(DWORD frontId)
{
	std::lock_guard<std::mutex> lock(m_SessionLock);
	m_SessionChannel.erase(frontId);
}

void ChannelContainer::LoadDBRooms()
{
	Hub::PostDB(MSG_TYPE_DB_1, [this](MongoDB& db)
	{
		printf("LoadRoom Begin\n");
		for (const auto& room : db.LoadRooms(1000))
		{
			const int roomId = std::get<0>(room);
			// 채널 도입 전에 저장된 방(0)은 GWPM 채팅방이다. DB 에 방을 만드는 앱은 GWPM 뿐이었다.
			const int saved = std::get<3>(room);
			Channel* channel = Search(saved == 0 ? ChannelGwpm : static_cast<DWORD>(saved));
			if (channel == nullptr)
			{
				SYSLOG().Write("[HUB/channel] room %d skipped (unknown channel %d)\n", roomId, saved);
				continue;
			}
			channel->Rooms.RestoreRoom(db, roomId, std::get<1>(room));
		}
		printf("LoadRoom End\n");
	});
}

ChannelContainer& GetChannelContainer()
{
	static ChannelContainer container;
	return container;
}

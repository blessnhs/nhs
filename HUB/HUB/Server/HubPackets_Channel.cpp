#include "StdAfx.h"
#include "PacketRegistry.h"
#include "CHANNEL.pb.h"

// =====================================================================
// 채널 패킷: CHANNEL_ENTER / CHANNEL_USER_LIST / CHANNEL_USER_SEARCH
// 프로토콜은 PROTOCOL/CHANNEL.proto (기존 .proto 와 분리)
// =====================================================================

using namespace google;

namespace
{
	constexpr size_t MaxChannelUsers = 50;

	void FillChannelUser(CHANNEL_USER_INFO* info, const PlayerPtr& player)
	{
		info->set_var_player_id(player->GetId());
		info->set_var_name(player->GetName());
		info->set_var_picture_uri(player->m_Account.GetPicture_url());
		info->set_var_in_room(!player->GetRoom().empty());
	}
}

// 로그인 전에 채널 선택. 없는 채널도 기억해 두어 이어지는 LOGIN / RECONNECT 가 기본 채널로 들어가지 않고 거절되게 한다.
HUB_PACKET_NOLOGIN(CHANNEL_ENTER_REQ)
{
	const DWORD channelId = static_cast<DWORD>(req.var_channel_id());
	CHANNEL_ENTER_RES res;
	res.set_var_channel_id(req.var_channel_id());

	const Channel* channel = CHANNELMGR.Search(channelId);
	if (pPlayer != NULL)
	{
		// 로그인 후에는 채널을 바꿀 수 없다. 다시 접속해야 한다.
		if (pPlayer->GetChannel() != channelId)
			channel = nullptr;
	}
	else
		CHANNELMGR.SelectSession(Client->GetId(), frontSid, channelId);

	res.set_var_code(channel ? Success : SystemError);
	if (channel)
		res.set_var_name(channel->GetName());
	REPLY(res);
}

HUB_PACKET(CHANNEL_USER_LIST_REQ)
{
	const auto players = CHANNELMGR.Of(pPlayer).VisiblePlayers(pPlayer);
	const size_t offset = req.var_offset() > 0 ? static_cast<size_t>(req.var_offset()) : 0;

	CHANNEL_USER_LIST_RES res;
	res.set_var_code(Success);
	res.set_var_offset(static_cast<int>(offset));
	res.set_var_total_count(static_cast<int>(players.size()));
	for (size_t i = offset; i < players.size() && i - offset < MaxChannelUsers; ++i)
		FillChannelUser(res.add_var_users(), players[i]);
	REPLY(res);
}

HUB_PACKET(CHANNEL_USER_SEARCH_REQ)
{
	CHANNEL_USER_SEARCH_RES res;
	res.set_var_keyword(req.var_keyword());
	if (req.var_keyword().empty() || req.var_keyword().size() > 64)
	{
		res.set_var_code(SystemError);
		REPLY(res);
		return;
	}

	const auto players = CHANNELMGR.Of(pPlayer).VisiblePlayers(pPlayer, req.var_keyword());
	res.set_var_code(Success);
	for (size_t i = 0; i < players.size() && i < MaxChannelUsers; ++i)
		FillChannelUser(res.add_var_users(), players[i]);
	REPLY(res);
}

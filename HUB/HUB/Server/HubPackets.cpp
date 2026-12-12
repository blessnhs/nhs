#include "StdAfx.h"
#include "PacketRegistry.h"

// =====================================================================
// 새 패킷 핸들러는 여기에 추가한다. (tools/add_packet 이 자동으로 뒤에 붙임)
// 기존 패킷은 분야별 파일에 있다:
//   HubPackets_Account.cpp / HubPackets_Room.cpp / HubPackets_Camera.cpp / HubPackets_Board.cpp
// 사용법은 Server/PacketRegistry.h 상단 주석 참고.
//
// 예)
// HUB_PACKET(FOO_REQ)
// {
//     FOO_RES res;
//     res.set_var_code(Success);
//     REPLY(res);
// }
// =====================================================================

using namespace google;

// ---- add_packet.py: 아래에 자동 추가 ----

// ID_PKT_VIEWING_QUOTA_REQ = 89
HUB_PACKET(VIEWING_QUOTA_REQ)
{
	const auto requestId = req.var_request_id();
	const int seconds = req.var_seconds();
	const bool reward = req.var_reward();
	if (requestId.size() != 32 ||
		requestId.find_first_not_of("0123456789abcdef") != std::string::npos ||
		seconds < 0 || seconds > 5 || (reward && seconds != 0))
		return;

	Hub::PostDB(Client->GetMyDBTP(), [Client, pPlayer, frontSid, requestId, seconds, reward](MongoDB& db)
	{
		VIEWING_QUOTA_RES res;
		res.set_var_request_id(requestId);
		const bool premium = pPlayer->IsPremium();
		res.set_var_is_premium(premium);
		MongoDB::ViewingQuota quota;
		const bool ok = premium || db.UpdateViewingQuota(pPlayer->GetDBIndex(), seconds,
			reward ? requestId : std::string{}, quota);
		if (!ok)
			res.set_var_code(DataBaseError);
		else if (!premium && quota.remainingSeconds == 0)
			res.set_var_code(ViewingTimeExhausted);
		else
			res.set_var_code(Success);
		res.set_var_remaining_seconds(quota.remainingSeconds);
		res.set_var_bonus_seconds(quota.bonusSeconds);
		res.set_var_reward_granted(quota.rewardGranted);
		REPLY(res);
	});
}

#include "StdAfx.h"
#include "PacketRegistry.h"

// =====================================================================
// 게시판성 패킷: NOTICE(공지), PRAY(기도문 목록/등록), QNA(문의)
// =====================================================================

using namespace google;

// 공지사항 조회
HUB_PACKET(NOTICE_REQ)
{
	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid](MongoDB& db)
	{
		auto notice_list = db.NoticeInfoInfo();

		NOTICE_RES res;
		for (const auto& notice : notice_list)
		{
			auto data = res.add_var_list();
			data->set_var_id(std::get<0>(notice));
			data->set_var_content(std::get<1>(notice));
			data->set_var_date(std::get<2>(notice));
		}

		REPLY(res);
	});
}

// 기도문 목록
HUB_PACKET(PRAY_MESSAGE_REQ)
{
	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid](MongoDB& db)
	{
		auto praylist = db.PrayList();

		PRAY_MESSAGE_RES res;
		res.set_var_code(Success);

		for (const auto& pray : praylist)
		{
			auto info = res.add_var_list();
			info->mutable_var_name()->assign(std::get<0>(pray));
			info->mutable_var_message()->assign(std::get<1>(pray));
			info->mutable_var_time()->assign(std::get<2>(pray));
		}
		REPLY(res);
	});
}

// 기도문 등록
HUB_PACKET(PRAY_MESSAGE_REG_REQ)
{
	std::string prayMsg = req.var_message();
	std::string userName = pPlayer->GetName();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid,
		prayMsg = std::move(prayMsg),
		userName = std::move(userName)](MongoDB& db)
	{
		db.UpdaetPray(userName, prayMsg);

		PRAY_MESSAGE_RES res;
		res.set_var_code(Success);
		REPLY(res);
	});
}

// 문의 등록 (비로그인도 저장은 함, 응답은 로그인 유저에게만. 빈 메시지 / 2048 바이트 초과 무시)
HUB_PACKET_NOLOGIN(QNA_REQ)
{
	if (req.var_message().length() > 2048 || req.var_message().empty())
		return;

	const INT64 pid = (pPlayer != NULL) ? pPlayer->GetId() : 0;
	const bool loggedIn = (pPlayer != NULL);
	std::string qnsMsg = req.var_message();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, pid, loggedIn, qnsMsg = std::move(qnsMsg)](MongoDB& db) mutable
	{
		boost::replace_all(qnsMsg, "'", "''");

		int ret = db.UpdaetQNS(pid, qnsMsg);
		ErrorCode code = (ret == 0) ? ErrorCode::Success : ErrorCode::DataBaseError;
		SYSLOG().Write("[QNA] pid=%lld ret=%d msg=%s\n", static_cast<long long>(pid), ret, qnsMsg.c_str());

		if (!loggedIn)
			return;

		QNA_RES res;
		res.set_var_code(code);
		REPLY(res);
	});
}

// 메일 목록 조회 (CCA 60초 하트비트 겸용 — 등록되어야 pPlayer->m_AliveTime 이 갱신되어 5분 킥이 방지됨)
HUB_PACKET(MAIL_LIST_REQ)
{
	MAIL_LIST_RES res;
	res.set_var_code(Success);
	REPLY(res);
}

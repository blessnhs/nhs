#pragma once

// =====================================================================
// HUB 패킷 자동 등록
//
//   HUB_PACKET(FOO_REQ)            // 로그인 필요 (pPlayer != NULL 보장)
//   {
//       FOO_RES res;
//       REPLY(res);
//   }
//
//   HUB_PACKET_NOLOGIN(FOO_REQ)    // 로그인 전 허용 (pPlayer 는 NULL 일 수 있음)
//
// - 패킷 ID 는 FOO_REQ 의 `id` default 값에서 자동으로 얻는다. (enum 이름 불필요)
// - HubProcess.h 선언 / ADD_NET_FUNC 등록이 필요 없다.
// - 본문에서 쓸 수 있는 변수: req, pPlayer, pBuffer, Client, frontSid
// - 비동기 람다에서 REPLY 를 쓰려면 Client, frontSid 를 캡처한다.
//   Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid](MongoDB& db) { ...; REPLY(res); });
// - 기존 ADD_NET_FUNC 핸들러보다 우선한다. 같은 ID 가 양쪽에 있으면 이쪽이 처리.
// =====================================================================

#include <functional>
#include <unordered_map>
#include <vector>
#include <atomic>

namespace HubPacket
{
	typedef std::function<void(boost::shared_ptr<XDATA>, boost::shared_ptr<GSClient>)> Handler;

	struct Entry
	{
		DWORD (*GetId)();		// static 초기화 순서 문제를 피하려고 ID 는 첫 디스패치 때 구한다.
		Handler Fn;
		const char* Name;
	};

	inline std::vector<Entry>& Pending()
	{
		static std::vector<Entry> v;
		return v;
	}

	inline bool Register(DWORD (*getId)(), Handler fn, const char* name)
	{
		Pending().push_back(Entry{ getId, std::move(fn), name });
		return true;
	}

	inline const std::unordered_map<DWORD, Entry>& Table()
	{
		// C++11 magic static: 최초 1회만 스레드 안전하게 생성, 이후 읽기 전용
		static const std::unordered_map<DWORD, Entry> table = []()
		{
			std::unordered_map<DWORD, Entry> t;
			for (auto& e : Pending())
			{
				const DWORD id = e.GetId();
				auto it = t.find(id);
				if (it != t.end())
				{
					SYSLOG().Write("[HubPacket] duplicate id=%lu %s / %s (뒤의 것 무시)\n", id, it->second.Name, e.Name);
					continue;
				}
				t.emplace(id, e);
			}
			return t;
		}();
		return table;
	}

	// 처리했으면 true, 등록된 핸들러가 없으면 false
	inline bool Dispatch(const boost::shared_ptr<XDATA>& pBuffer, const boost::shared_ptr<GSClient>& Client)
	{
		const auto& t = Table();
		auto it = t.find(pBuffer->MainId);
		if (it == t.end())
			return false;
		it->second.Fn(pBuffer, Client);
		return true;
	}

	inline void LogLimited(std::atomic<unsigned long>& counter, const char* fmt, const char* name, unsigned id, DWORD frontSid)
	{
		const unsigned long n = counter.fetch_add(1, std::memory_order_relaxed) + 1;
		if (n <= 16 || n % 1024 == 0)
			SYSLOG().Write(fmt, name, id, frontSid, n);
	}
}

#define HUB_PACKET_IMPL_(REQ, NEED_LOGIN)	\
	static void HubPkt_##REQ(REQ& req, PlayerPtr pPlayer, boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> Client, const DWORD frontSid);	\
	static DWORD HubPktId_##REQ() { return static_cast<DWORD>(REQ::default_instance().id()); }	\
	static const bool HubPktReg_##REQ = HubPacket::Register(&HubPktId_##REQ,	\
		[](boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> Client)	\
		{	\
			const DWORD frontSid = static_cast<DWORD>(pBuffer->Reserve2);	\
			REQ req;	\
			if (!req.ParseFromArray(pBuffer->m_Buffer.GetBuffer(), pBuffer->Length))	\
			{	\
				static std::atomic<unsigned long> s_fail{0};	\
				HubPacket::LogLimited(s_fail, "[HubPacket] parse fail %s id=%u frontSid=%lu (count=%lu)\n", #REQ, pBuffer->MainId, frontSid);	\
				return;	\
			}	\
			PlayerPtr pPlayer = PLAYERMGR.Search(Client->GetId(), frontSid);	\
			if ((NEED_LOGIN) && pPlayer == NULL)	\
				return;	\
			if (pPlayer != NULL) pPlayer->m_AliveTime.store(GetTickCount(), std::memory_order_relaxed);	\
			HubPkt_##REQ(req, pPlayer, pBuffer, Client, frontSid);	\
		}, #REQ);	\
	static void HubPkt_##REQ(REQ& req, PlayerPtr pPlayer, boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> Client, const DWORD frontSid)

#define HUB_PACKET(REQ)				HUB_PACKET_IMPL_(REQ, true)
#define HUB_PACKET_NOLOGIN(REQ)		HUB_PACKET_IMPL_(REQ, false)

// 클라이언트 공인 IP (Front 가 CLIENT_ADDR_NTY 로 알려줌). 다이렉트 연결 주소 안내용 — 구현은 HubPackets_Camera.cpp
namespace HubDirect
{
	void SetPublicIp(DWORD frontId, DWORD frontSid, const std::string& ip);
	std::string GetPublicIp(DWORD frontId, DWORD frontSid);
	void Erase(DWORD frontId, DWORD frontSid);
	void EraseFront(DWORD frontId);
}

// 요청한 클라이언트에게 응답
#define REPLY(MSG)					SEND_PROTO_BUFFER(MSG, Client, frontSid)
// 다른 플레이어에게 전송 (PlayerPtr)
#define SEND_TO_PLAYER(MSG, TARGET)	\
	{	\
		PlayerPtr _t_ = (TARGET);	\
		if (_t_ != NULL)	\
		{	\
			GSCLIENT_PTR _s_ = SERVER.GetClient(_t_->GetPair());	\
			if (_s_) SEND_PROTO_BUFFER(MSG, _s_, _t_->GetFrontSid())	\
		}	\
	}

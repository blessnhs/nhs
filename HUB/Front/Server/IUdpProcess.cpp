#include "StdAfx.h"
#include "IUdpProcess.h"

#include <mutex>
#include <unordered_map>

// UDP Front 중계 — 설명은 IUdpProcess.h 참고 (2026-12-02, 예전 REG_USER_UDP / BROAD_ROOM 뼈대 대체)

namespace
{
	const DWORD AllowLifeMs = 30 * 1000;		// ALLOW 후 이 시간 안에 등록해야 함
	const DWORD IdleLifeMs = 30 * 1000;			// 등록 후 양쪽 모두 이 시간 동안 조용하면 삭제
	const DWORD SweepIntervalMs = 5 * 1000;
	const size_t MaxSessions = 4096;

	struct Endpoint
	{
		std::string Ip;
		USHORT Port = 0;
		GSCLIENT_PTR Via;		// 이 앱이 보낸 Front UDP 포트. 같은 포트로 돌려보내야 상대 공유기(NAT)가 받아 준다
		DWORD LastSeen = 0;

		bool Registered() const { return Port != 0 && Via != NULL; }
		bool Is(const std::string& ip, int port) const { return Port == port && Ip == ip; }
	};

	struct Session
	{
		DWORD Created = 0;
		Endpoint Ep[2];			// [0] 카메라, [1] 시청자
	};

	std::mutex g_lock;
	std::unordered_map<uint64_t, Session> g_sessions;
	DWORD g_lastSweep = 0;

	// 오래된 세션 정리 (g_lock 안에서 호출)
	void SweepLocked(DWORD now)
	{
		if (now - g_lastSweep < SweepIntervalMs)
			return;
		g_lastSweep = now;

		for (auto it = g_sessions.begin(); it != g_sessions.end(); )
		{
			const Session& s = it->second;
			DWORD last = s.Created;
			for (const auto& e : s.Ep)
				if (e.Registered() && now - e.LastSeen < now - last)
					last = e.LastSeen;

			const bool anyRegistered = s.Ep[0].Registered() || s.Ep[1].Registered();
			const DWORD life = anyRegistered ? IdleLifeMs : AllowLifeMs;
			if (now - last > life)
				it = g_sessions.erase(it);
			else
				++it;
		}
	}

	bool ReadToken(const boost::shared_ptr<XDATA>& p, uint64_t& token)
	{
		if (p->Length < sizeof(uint64_t))
			return false;
		memcpy(&token, p->m_Buffer.GetBuffer(), sizeof(uint64_t));
		return token != 0;
	}

	void SendTo(const GSCLIENT_PTR& via, const std::string& ip, USHORT port, WORD mainId, const BYTE* data, DWORD len)
	{
		if (via == NULL || len > 0xFFFF - 16)
			return;
		auto sock = via->GetUDPSocket();
		if (sock)
			sock->WriteToPacket(ip.c_str(), port, mainId, 0, data, static_cast<WORD>(len));
	}
}

namespace FrontUdpRelay
{
	void Allow(uint64_t token)
	{
		if (token == 0)
			return;

		std::lock_guard<std::mutex> g(g_lock);
		const DWORD now = GetTickCount();
		SweepLocked(now);

		if (g_sessions.size() >= MaxSessions && g_sessions.find(token) == g_sessions.end())
		{
			SYSLOG().Write("[Front/UDP] session table full (%u)\n", static_cast<unsigned>(g_sessions.size()));
			return;
		}

		Session& s = g_sessions[token];		// 이미 있으면 (양쪽 링크로 두 번 옴) 그대로 둔다
		if (s.Created == 0)
			s.Created = now;
	}
}

IUdpProcess::IUdpProcess(void)
{
}

IUdpProcess::~IUdpProcess(void)
{
}

VOID IUdpProcess::Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport)
{
	using namespace FrontUdpRelay;

	if (pBuffer == NULL || pClient == NULL || remoteport <= 0)
		return;

	uint64_t token = 0;
	if (!ReadToken(pBuffer, token))
		return;

	const BYTE* data = reinterpret_cast<const BYTE*>(pBuffer->m_Buffer.GetBuffer());
	const DWORD len = pBuffer->Length;
	const DWORD now = GetTickCount();

	// 전송은 잠금 밖에서 (WriteToPacket 은 복사 후 비동기 전송이지만 소켓 잠금을 잡는다)
	GSCLIENT_PTR toVia;
	std::string toIp;
	USHORT toPort = 0;
	WORD toMain = 0;
	BYTE ack[sizeof(uint64_t) + 2] = { 0 };
	bool sendAck = false;

	{
		std::lock_guard<std::mutex> g(g_lock);
		SweepLocked(now);

		auto it = g_sessions.find(token);

		switch (pBuffer->MainId)
		{
		case UDP_REG:
		{
			if (len < sizeof(uint64_t) + 1)
				return;
			const BYTE role = data[sizeof(uint64_t)];
			if (role > 1)
				return;

			memcpy(ack, &token, sizeof(uint64_t));
			ack[sizeof(uint64_t)] = role;
			ack[sizeof(uint64_t) + 1] = 0;
			if (it != g_sessions.end())
			{
				// 주소가 바뀌어도(와이파이 ↔ 모바일, 공유기 포트 재할당) 토큰을 가진 쪽의 최신 주소로 갱신
				Endpoint& e = it->second.Ep[role];
				e.Ip = remoteaddress;
				e.Port = static_cast<USHORT>(remoteport);
				e.Via = pClient;
				e.LastSeen = now;
				ack[sizeof(uint64_t) + 1] = 1;
			}
			sendAck = true;		// 토큰을 아직 모르면(ALLOW 가 늦음) ok=0 → 앱이 재시도
			break;
		}

		case UDP_DATA:		// 카메라 → 시청자
		case UDP_CTRL:		// 시청자 → 카메라
		{
			if (it == g_sessions.end())
				return;
			const int from = (pBuffer->MainId == UDP_DATA) ? 0 : 1;
			Endpoint& src = it->second.Ep[from];
			const Endpoint& dst = it->second.Ep[1 - from];
			if (!src.Registered() || !src.Is(remoteaddress, remoteport))
				return;			// 등록한 주소가 아니면 버림
			src.LastSeen = now;
			if (!dst.Registered())
				return;
			toVia = dst.Via;
			toIp = dst.Ip;
			toPort = dst.Port;
			toMain = pBuffer->MainId;
			break;
		}

		case UDP_BYE:
		{
			if (it == g_sessions.end() || len < sizeof(uint64_t) + 1)
				return;
			const BYTE role = data[sizeof(uint64_t)];
			if (role > 1 || !it->second.Ep[role].Is(remoteaddress, remoteport))
				return;
			it->second.Ep[role] = Endpoint();
			if (!it->second.Ep[1 - role].Registered())
				g_sessions.erase(it);
			return;
		}

		default:
			return;
		}
	}

	if (sendAck)
	{
		SendTo(pClient, remoteaddress, static_cast<USHORT>(remoteport), UDP_REG_ACK, ack, sizeof(ack));
		return;
	}

	if (toMain != 0)
		SendTo(toVia, toIp, toPort, toMain, data, len);
}

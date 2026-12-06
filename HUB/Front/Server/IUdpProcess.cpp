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
		BYTE LocalIp4[4] = { 0, 0, 0, 0 };	// 앱이 보고한 사설 IPv4 (선택, 같은 NAT 내 홀펀칭 후보)
		USHORT LocalPort = 0;
		GSCLIENT_PTR Via;		// 이 앱이 보낸 Front UDP 포트. 같은 포트로 돌려보내야 상대 공유기(NAT)가 받아 준다
		DWORD LastSeen = 0;

		bool Registered() const { return Port != 0 && Via != NULL; }
		bool Is(const std::string& ip, int port) const { return Port == port && Ip == ip; }
	};

	bool ParseIpv4(const std::string& ip, BYTE out[4])
	{
		unsigned int a = 0, b = 0, c = 0, d = 0;
		char extra = 0;
		if (sscanf_s(ip.c_str(), "%u.%u.%u.%u%c", &a, &b, &c, &d, &extra, 1) != 4)
			return false;
		if (a > 255 || b > 255 || c > 255 || d > 255)
			return false;
		out[0] = static_cast<BYTE>(a);
		out[1] = static_cast<BYTE>(b);
		out[2] = static_cast<BYTE>(c);
		out[3] = static_cast<BYTE>(d);
		return true;
	}

	bool BuildPeerInfo(uint64_t token, BYTE peerRole, const Endpoint& peer, bool includeLocal, BYTE out[21])
	{
		BYTE extIp4[4] = { 0, 0, 0, 0 };
		if (!peer.Registered() || !ParseIpv4(peer.Ip, extIp4))
			return false;

		memset(out, 0, 21);
		memcpy(out, &token, sizeof(uint64_t));
		out[8] = peerRole;
		memcpy(out + 9, extIp4, 4);
		memcpy(out + 13, &peer.Port, sizeof(USHORT));
		if (includeLocal && peer.LocalPort != 0)
		{
			memcpy(out + 15, peer.LocalIp4, 4);
			memcpy(out + 19, &peer.LocalPort, sizeof(USHORT));
		}
		return true;
	}

	struct PeerNotice
	{
		bool Valid = false;
		GSCLIENT_PTR Via;
		std::string Ip;
		USHORT Port = 0;
		BYTE Payload[21] = { 0 };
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
	PeerNotice noticeSelf;
	PeerNotice noticePeer;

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
				if (len >= sizeof(uint64_t) + 1 + 6)
				{
					memcpy(e.LocalIp4, data + sizeof(uint64_t) + 1, 4);
					memcpy(&e.LocalPort, data + sizeof(uint64_t) + 5, sizeof(USHORT));
				}
				else
				{
					memset(e.LocalIp4, 0, sizeof(e.LocalIp4));
					e.LocalPort = 0;
				}
				ack[sizeof(uint64_t) + 1] = 1;

				// 양쪽 모두 등록되었으면 서로의 공인(+동일 NAT 시 사설) 주소를 교환 → P2P UDP 홀펀칭 시도
				const BYTE peerRole = static_cast<BYTE>(1 - role);
				const Endpoint& peer = it->second.Ep[peerRole];
				if (peer.Registered())
				{
					const bool samePublicIp = (e.Ip == peer.Ip);
					if (BuildPeerInfo(token, peerRole, peer, samePublicIp, noticeSelf.Payload))
					{
						noticeSelf.Valid = true;
						noticeSelf.Via = e.Via;
						noticeSelf.Ip = e.Ip;
						noticeSelf.Port = e.Port;
					}
					if (BuildPeerInfo(token, role, e, samePublicIp, noticePeer.Payload))
					{
						noticePeer.Valid = true;
						noticePeer.Via = peer.Via;
						noticePeer.Ip = peer.Ip;
						noticePeer.Port = peer.Port;
					}
				}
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
		if (noticeSelf.Valid)
			SendTo(noticeSelf.Via, noticeSelf.Ip, noticeSelf.Port, UDP_PEER_INFO, noticeSelf.Payload, sizeof(noticeSelf.Payload));
		if (noticePeer.Valid)
			SendTo(noticePeer.Via, noticePeer.Ip, noticePeer.Port, UDP_PEER_INFO, noticePeer.Payload, sizeof(noticePeer.Payload));
		return;
	}

	if (toMain != 0)
		SendTo(toVia, toIp, toPort, toMain, data, len);
}

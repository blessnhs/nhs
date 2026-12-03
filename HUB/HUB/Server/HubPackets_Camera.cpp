#include "StdAfx.h"
#include "PacketRegistry.h"

// =====================================================================
// 카메라 / 스트림 패킷
//   CLIENT_ADDR_NTY(다이렉트 연결 주소), AV_FRAME(H.264+AAC), CAMERA_WAKE_UP / CONTROL / LIST / REG / DEL,
//   STOP_STREAM, MACHINE_STATUS
// =====================================================================

using namespace google;

#include <mutex>
#include <random>
#include <unordered_map>

// =====================================================================
// 다이렉트 연결 (시청자 앱 → 카메라 앱 TCP 직접 접속) 주소 안내
//   - 카메라의 사설 IP / 대기 포트 : 클라이언트가 LOGIN_REQ / RECONNECT_REQ 로 보고 (Player::m_Ip, m_DirectPort)
//   - 카메라의 공인 IP             : HUB 는 Front 연결만 보이므로 Front 가 CLIENT_ADDR_NTY 로 알려줌 (frontSid 별 저장)
//   - CAMERA_WAKE_UP 때 일회용 키를 만들어 카메라/시청자 양쪽에 준다. 카메라는 이 키를 가진 접속만 받는다.
//   - 다이렉트 접속에 실패하면 지금처럼 AV_FRAME_REQ HUB 릴레이 (카메라가 시청자별로 자동 선택)
// =====================================================================
namespace
{
	std::mutex g_publicIpLock;
	struct FrontRelay
	{
		std::string instance;
		std::string ip;
		uint32_t port = 0;
	};
	std::unordered_map<DWORD, FrontRelay> g_frontRelays;
	std::unordered_map<DWORD, std::unordered_map<DWORD, std::string>> g_publicIp;

	std::string MakeDirectKey()
	{
		static thread_local std::mt19937_64 rng{ std::random_device{}() ^ (static_cast<uint64_t>(GetTickCount64()) << 20) };
		char buf[40];
		sprintf_s(buf, "%016llx%016llx", static_cast<unsigned long long>(rng()), static_cast<unsigned long long>(rng()));
		return buf;
	}

	// UDP Front 중계 토큰 (0 이 아닌 64비트 난수)
	uint64_t MakeUdpToken()
	{
		static thread_local std::mt19937_64 rng{ std::random_device{}() ^ (static_cast<uint64_t>(GetTickCount64()) << 24) };
		uint64_t t = 0;
		while (t == 0)
			t = rng();
		return t;
	}
}

namespace HubDirect
{
	void SetPublicIp(DWORD frontId, DWORD frontSid, const std::string& ip)
	{
		std::lock_guard<std::mutex> g(g_publicIpLock);
		g_publicIp[frontId][frontSid] = ip;
	}

	std::string GetPublicIp(DWORD frontId, DWORD frontSid)
	{
		std::lock_guard<std::mutex> g(g_publicIpLock);
		const auto front = g_publicIp.find(frontId);
		if (front == g_publicIp.end())
			return {};
		const auto it = front->second.find(frontSid);
		return it != front->second.end() ? it->second : std::string();
	}

	void Erase(DWORD frontId, DWORD frontSid)
	{
		std::lock_guard<std::mutex> g(g_publicIpLock);
		const auto front = g_publicIp.find(frontId);
		if (front != g_publicIp.end())
		{
			front->second.erase(frontSid);
			if (front->second.empty())
				g_publicIp.erase(front);
		}
	}

	void EraseFront(DWORD frontId)
	{
		std::lock_guard<std::mutex> g(g_publicIpLock);
		g_publicIp.erase(frontId);
		g_frontRelays.erase(frontId);
	}
}

// Front → HUB 내부 알림: 클라이언트 공인 IP. (클라이언트가 직접 보낸 것은 Front 가 차단한다)
HUB_PACKET_NOLOGIN(CLIENT_ADDR_NTY)
{
	const DWORD frontId = Client->GetId();
	HubDirect::SetPublicIp(frontId, frontSid, req.var_public_ip());
	FrontRelay relay;
	if (req.var_front_instance_id().size() <= 75)
		relay.instance = req.var_front_instance_id();
	if (!req.var_front_udp_ip().empty() && req.var_front_udp_ip().size() <= 15 &&
		req.var_front_udp_port() > 0 && req.var_front_udp_port() <= 65533)
	{
		relay.ip = req.var_front_udp_ip();
		relay.port = req.var_front_udp_port();
	}
	std::lock_guard<std::mutex> lock(g_publicIpLock);
	g_frontRelays[frontId] = std::move(relay);
}

// 카메라 → 시청자 H.264 + AAC 스트림 릴레이.
// 이미 압축된 데이터라 gzip 하지 않는다 (WritePacket 은 760 바이트 초과 시 gzip 함).
HUB_PACKET(AV_FRAME_REQ)
{
	AV_FRAME_RES res;
	res.set_var_from_player_id(pPlayer->GetId());
	res.set_var_width(req.var_width());
	res.set_var_height(req.var_height());
	res.set_var_rotation(req.var_rotation());
	res.mutable_var_samples()->Swap(req.mutable_var_samples());	// 복사 없이 이동

	const std::string bytes = res.SerializeAsString();

	for (const auto pid : req.var_to_player_id())
	{
		PlayerPtr pTarget = PLAYERMGR.Search(pid);
		if (pTarget == NULL)
		{
			// 시청자가 나갔으면 카메라에게 중지 요청
			STOP_STREAM_RES stop;
			stop.set_var_code(Success);
			stop.set_var_to_player_id(pid);
			REPLY(stop);
			continue;
		}

		GSCLIENT_PTR pSession = SERVER.GetClient(pTarget->GetPair());
		if (pSession && pSession->GetConnected() == TRUE)
		{
			pSession->GetTCPSocket()->WritePacketNoneCompress(static_cast<WORD>(res.id()), 0,
				reinterpret_cast<const BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()), pTarget->GetFrontSid());
		}
	}
}

// (2026-12-02 삭제) BITMAP_MESSAGE_REQ / AUDIO_MESSAGE_REQ 릴레이 — 구버전 JPEG/PCM 스트림. 이제 들어와도 무시됨

// 카메라 기동: 대상 카메라와 요청자 양쪽에 전달 + 다이렉트 연결 정보
HUB_PACKET(CAMERA_WAKE_UP_REQ)
{
	PlayerPtr pTarget = PLAYERMGR.Search(req.var_to_player_id());
	if (pTarget == NULL)
		return;

	// 같은 구글 계정(DB INDEX)의 카메라만 볼 수 있다. (카메라 주소를 알려주므로 반드시 확인)
	if (pTarget->GetDBIndex() != pPlayer->GetDBIndex())
	{
		static std::atomic<unsigned long> s_deny{0};
		HubPacket::LogLimited(s_deny, "[HubPacket] %s other account camera id=%u frontSid=%lu (count=%lu)\n",
			"CAMERA_WAKE_UP_REQ", static_cast<unsigned>(req.var_to_player_id()), frontSid);
		return;
	}

	const std::string key = MakeDirectKey();
	FrontRelay relay;
	bool sharedFront = pTarget->GetFront() == Client->GetId();
	{
		std::lock_guard<std::mutex> lock(g_publicIpLock);
		const auto cameraFront = g_frontRelays.find(pTarget->GetFront());
		if (cameraFront != g_frontRelays.end())
		{
			relay = cameraFront->second;
			const auto viewerFront = g_frontRelays.find(Client->GetId());
			sharedFront = sharedFront || (!relay.instance.empty() && viewerFront != g_frontRelays.end() &&
				viewerFront->second.instance == relay.instance);
		}
	}
	// Both clients register on the camera's Front.
	const uint64_t udpToken = sharedFront || relay.port != 0 ? MakeUdpToken() : 0;
	if (udpToken != 0)
	{
		UDP_RELAY_ALLOW allow;
		allow.set_var_token(udpToken);
		SEND_TO_PLAYER(allow, pTarget)
	}

	CAMERA_WAKE_UP_RES res;
	res.set_var_machine_id(req.var_machine_id());
	res.set_var_type(req.var_type());
	res.set_var_direct_key(key);
	res.set_var_udp_token(udpToken);
	if (relay.port != 0)
	{
		res.set_var_front_udp_ip(relay.ip);
		res.set_var_front_udp_port(relay.port);
	}

	// 요청을 받은 대상 (카메라): 키만 준다. 이 키로 들어오는 시청자(var_to_player_id)의 다이렉트 접속을 허용
	res.set_var_to_player_id(pPlayer->GetId());
	SEND_TO_PLAYER(res, pTarget)

	// 요청한 대상: 뷰어 창을 띄울 타이밍 + 카메라 주소. 다이렉트 접속을 시도하고 안 되면 릴레이로 계속 받는다
	res.set_var_to_player_id(pTarget->GetId());
	if (pTarget->m_DirectPort > 0)
	{
		res.set_var_direct_port(pTarget->m_DirectPort);
		res.set_var_direct_local_ip(pTarget->m_Ip);
		res.set_var_direct_public_ip(HubDirect::GetPublicIp(pTarget->GetFront(), pTarget->GetFrontSid()));
	}
	REPLY(res);
}

// 카메라 제어 명령을 대상 플레이어에게 릴레이
HUB_PACKET(CAMERA_CONTROL_REQ)
{
	PlayerPtr pTarget = PLAYERMGR.Search(req.var_player_id());
	if (pTarget == NULL)
		return;

	CAMERA_CONTROL_RES res;
	res.set_var_code(Success);
	res.set_var_type(req.var_type());
	res.set_var_machine_id(req.var_machine_id());
	res.set_var_player_id(req.var_player_id());

	SEND_TO_PLAYER(res, pTarget)
}

// 등록 카메라 목록 (구매 이력 있으면 999 개, 없으면 5 개. 본인 기기 제외)
HUB_PACKET(CAMERA_LIST_REQ)
{
	const int count = (pPlayer->m_PurchaseList.size() > 0) ? 999 : 5;

	Hub::PostDB(Client->GetMyDBTP(), [Client, pPlayer, frontSid, count](MongoDB& db)
	{
		CAMERA_LIST_RES res;
		res.set_var_code(Success);

		auto camList = db.RegCameraList(pPlayer->GetDBIndex(), count);
		for (const auto& cam : camList)
		{
			if (pPlayer->GetMachineId() == std::get<1>(cam))
				continue;

			auto caminfo = res.add_var_camera();
			caminfo->set_var_machine_name(std::get<2>(cam));
			caminfo->set_var_machine_id(std::get<1>(cam));

			auto player = PLAYERMGR.SearchByMachineId(std::get<1>(cam));
			if (player != NULL)
			{
				caminfo->set_var_player_id(player->GetId());
				caminfo->set_var_ip(player->m_Ip);
			}
		}

		REPLY(res);
	});
}

// 카메라 등록
HUB_PACKET(REG_CAMERA_REQ)
{
	std::string machineId = req.var_machine_id();
	std::string camName = req.var_cam_name();

	Hub::PostDB(Client->GetMyDBTP(), [Client, pPlayer, frontSid,
		machineId = std::move(machineId),
		camName = std::move(camName)](MongoDB& db)
	{
		REG_CAMERA_RES res;
		db.RegisterCamera(pPlayer->GetDBIndex(), machineId, camName);
		REPLY(res);
	});
}

// 카메라 삭제
HUB_PACKET(DEL_CAMERA_REQ)
{
	std::string machineId = req.var_machine_id();

	Hub::PostDB(Client->GetMyDBTP(), [Client, pPlayer, frontSid, machineId = std::move(machineId)](MongoDB& db)
	{
		DEL_CAMERA_RES res;
		res.set_var_machine_id(machineId);

		db.DeleteCamera(pPlayer->GetDBIndex(), machineId);

		REPLY(res);
	});
}

// 스트림 중지: 같은 DB 계정의 모든 접속 세션에 브로드캐스트
HUB_PACKET(STOP_STREAM_REQ)
{
	STOP_STREAM_RES res;
	res.set_var_code(Success);
	res.set_var_to_player_id(pPlayer->GetId());

	PLAYERMGR.BroadCast(res, pPlayer->GetDBIndex());
}

// 기기 배터리 상태를 대상 플레이어들에게 릴레이
HUB_PACKET(MACHINE_STATUS_REQ)
{
	MACHINE_STATUS_RES res;
	res.set_var_battery(req.var_battery());

	for (const auto pid : req.var_to_player_id())
		SEND_TO_PLAYER(res, PLAYERMGR.Search(pid))
}

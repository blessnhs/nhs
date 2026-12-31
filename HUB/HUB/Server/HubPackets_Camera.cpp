#include "StdAfx.h"
#include "PacketRegistry.h"
#include "GooglePlayBilling.h"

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

	std::mutex g_alertCooldownLock;
	std::unordered_map<std::string, ULONGLONG> g_alertCooldown;
	constexpr ULONGLONG kAlertCooldownMs = 15000;

	bool AllowAlertCooldown(const std::string& machineId, int alertType)
	{
		const std::string key = machineId + ":" + std::to_string(alertType);
		const ULONGLONG now = GetTickCount64();
		std::lock_guard<std::mutex> lock(g_alertCooldownLock);
		auto it = g_alertCooldown.find(key);
		if (it != g_alertCooldown.end() && now - it->second < kAlertCooldownMs)
			return false;
		g_alertCooldown[key] = now;
		return true;
	}

	std::string ReadEnvString(const char* name)
	{
		char buf[1024] = {};
		const DWORD len = GetEnvironmentVariableA(name, buf, sizeof(buf));
		if (len == 0 || len >= sizeof(buf))
			return {};
		return std::string(buf, len);
	}

	void SendFcmNotifications(
		const std::vector<std::string>& tokens,
		const std::string& machineId,
		const std::string& camName,
		AlertEventType alertType,
		int level)
	{
		if (tokens.empty())
			return;

		const std::string title = (alertType == AlertSound) ? "CCA 소리 감지"
			: (alertType == AlertBatteryLow) ? "CCA 배터리 부족 경고"
			: "CCA 움직임 감지";
		const std::string body = (camName.empty() ? std::string("카메라") : camName)
			+ (alertType == AlertSound ? "에서 큰 소리가 감지되었습니다."
				: alertType == AlertBatteryLow ? "의 배터리가 부족합니다."
				: "에서 움직임이 감지되었습니다.")
			+ " (" + std::to_string(level) + "%)";

		const std::string webhookUrl = ReadEnvString("FCM_PUSH_WEBHOOK_URL");
		if (!webhookUrl.empty())
		{
			try
			{
				web::http::client::http_client client(utility::conversions::to_string_t(webhookUrl));
				web::json::value payload = web::json::value::object();
				web::json::value tokArr = web::json::value::array(tokens.size());
				for (size_t i = 0; i < tokens.size(); ++i)
					tokArr[i] = web::json::value::string(utility::conversions::to_string_t(tokens[i]));
				payload[U("tokens")] = tokArr;
				payload[U("title")] = web::json::value::string(utility::conversions::to_string_t(title));
				payload[U("body")] = web::json::value::string(utility::conversions::to_string_t(body));
				payload[U("machineId")] = web::json::value::string(utility::conversions::to_string_t(machineId));
				payload[U("alertType")] = web::json::value::number(static_cast<int>(alertType));
				payload[U("level")] = web::json::value::number(level);

				auto req = client.request(web::http::methods::POST, U(""), payload);
				req.wait();
				auto res = req.get();
				SYSLOG().Write("[HUB/alert] FCM webhook status=%u tokens=%zu\n",
					static_cast<unsigned>(res.status_code()), tokens.size());
			}
			catch (const std::exception&)
			{
				SYSLOG().Write("[HUB/alert] FCM webhook request failed\n");
			}
			return;
		}

		std::string projectId;
		std::string accessToken;
		std::string fcmErr;
		if (!GooglePlayBilling::AcquireFcmAccessToken(projectId, accessToken, fcmErr))
		{
			projectId = ReadEnvString("FCM_PROJECT_ID");
			accessToken = ReadEnvString("FCM_ACCESS_TOKEN");
			if (projectId.empty() || accessToken.empty())
				return;
		}

		try
		{
			const std::string endpoint = "https://fcm.googleapis.com/v1/projects/" + projectId + "/messages:send";
			web::http::client::http_client client(utility::conversions::to_string_t(endpoint));

			for (const auto& token : tokens)
			{
				web::json::value notification = web::json::value::object();
				notification[U("title")] = web::json::value::string(utility::conversions::to_string_t(title));
				notification[U("body")] = web::json::value::string(utility::conversions::to_string_t(body));

				web::json::value data = web::json::value::object();
				data[U("machineId")] = web::json::value::string(utility::conversions::to_string_t(machineId));
				data[U("camName")] = web::json::value::string(utility::conversions::to_string_t(camName));
				data[U("alertType")] = web::json::value::string(utility::conversions::to_string_t(std::to_string(static_cast<int>(alertType))));
				data[U("level")] = web::json::value::string(utility::conversions::to_string_t(std::to_string(level)));

				web::json::value msg = web::json::value::object();
				msg[U("token")] = web::json::value::string(utility::conversions::to_string_t(token));
				msg[U("notification")] = notification;
				msg[U("data")] = data;

				web::json::value root = web::json::value::object();
				root[U("message")] = msg;

				web::http::http_request httpReq(web::http::methods::POST);
				httpReq.headers().add(U("Authorization"), utility::conversions::to_string_t("Bearer " + accessToken));
				httpReq.set_body(root);

				auto task = client.request(httpReq);
				task.wait();
				auto res = task.get();
				if (res.status_code() != web::http::status_codes::OK)
				{
					SYSLOG().Write("[HUB/alert] FCM HTTP v1 failed status=%u\n", static_cast<unsigned>(res.status_code()));
				}
			}
		}
		catch (const std::exception&)
		{
			SYSLOG().Write("[HUB/alert] FCM HTTP v1 exception\n");
		}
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
		PlayerPtr pTarget = CHANNELMGR.Of(pPlayer).FindPlayer(pid);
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

namespace
{
	void DispatchWakeUp(
		const GSCLIENT_PTR& Client,
		DWORD frontSid,
		const PlayerPtr& pPlayer,
		const PlayerPtr& pTarget,
		const std::string& machineId,
		int wakeType, int roomId = 0)
	{
		if (Client == NULL || Client->GetConnected() == false || pPlayer == NULL || pTarget == NULL)
			return;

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
		const uint64_t udpToken = sharedFront || relay.port != 0 ? MakeUdpToken() : 0;
		if (udpToken != 0)
		{
			UDP_RELAY_ALLOW allow;
			allow.set_var_token(udpToken);
			SEND_TO_PLAYER(allow, pTarget)
		}

		CAMERA_WAKE_UP_RES res;
		res.set_var_machine_id(machineId);
        res.set_var_type(wakeType);
        if (roomId != 0)
            res.set_var_room_number(roomId);
		res.set_var_direct_key(key);
		res.set_var_udp_token(udpToken);
		if (relay.port != 0)
		{
			res.set_var_front_udp_ip(relay.ip);
			res.set_var_front_udp_port(relay.port);
		}

		// Room call signaling uses separate roles to support simultaneous sending and viewing.
        if (roomId != 0)
            res.set_var_type(101);
        // 카메라: 시청자 ID 전달
        res.set_var_to_player_id(pPlayer->GetId());
		SEND_TO_PLAYER(res, pTarget)

		if (roomId != 0)
            res.set_var_type(102);
        // 시청자: 카메라 ID + 다이렉트 접속 주소 전달
        res.set_var_to_player_id(pTarget->GetId());
		if (pTarget->m_DirectPort > 0)
		{
			res.set_var_direct_port(pTarget->m_DirectPort);
			res.set_var_direct_local_ip(pTarget->m_Ip);
			res.set_var_direct_public_ip(HubDirect::GetPublicIp(pTarget->GetFront(), pTarget->GetFrontSid()));
		}
		REPLY(res);
	}
}

namespace HubRoomMedia
{
    void SetUpPeer(const PlayerPtr& viewer, const PlayerPtr& source, int roomId)
    {
        const auto front = SERVER.GetClient(viewer->GetFront());
        if (front && front->GetConnected())
            DispatchWakeUp(front, viewer->GetFrontSid(), viewer, source, source->GetMachineId(), 0, roomId);
    }
}

// 카메라 기동: 본인 계정 또는 가족 공유 권한이 있는 카메라 접속 허용
HUB_PACKET(CAMERA_WAKE_UP_REQ)
{
	PlayerPtr pTarget = CHANNELMGR.Of(pPlayer).FindPlayer(req.var_to_player_id());
	if (pTarget == NULL)
		return;

	std::string machineId = req.var_machine_id().empty() ? pTarget->GetMachineId() : req.var_machine_id();
	const int wakeType = req.var_type();
	const INT64 viewerIndex = pPlayer->GetDBIndex();
	const std::string viewerEmail = pPlayer->m_Email;
	const INT64 ownerIndex = pTarget->GetDBIndex();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, pPlayer, pTarget,
		machineId = std::move(machineId), wakeType, viewerIndex, viewerEmail, ownerIndex](MongoDB& db)
	{
		MongoDB::ViewingQuota quota;
		if (!pPlayer->IsPremium() &&
			(!db.UpdateViewingQuota(viewerIndex, 0, {}, quota) || quota.remainingSeconds == 0))
			return;

		bool canControl = false;
		if (viewerIndex != ownerIndex &&
			!db.CheckCameraAccess(viewerIndex, viewerEmail, ownerIndex, machineId, canControl))
		{
			static std::atomic<unsigned long> s_deny{0};
			HubPacket::LogLimited(s_deny, "[HubPacket] %s unauthorized camera id=%u frontSid=%lu (count=%lu)\n",
				"CAMERA_WAKE_UP_REQ", static_cast<unsigned>(pTarget->GetId()), frontSid);
			return;
		}
		DispatchWakeUp(Client, frontSid, pPlayer, pTarget, machineId, wakeType);
	});
}

// 카메라 제어 명령을 대상 플레이어에게 릴레이 (소유자 또는 제어 가능 가족 공유만 허용)
HUB_PACKET(CAMERA_CONTROL_REQ)
{
	PlayerPtr pTarget = CHANNELMGR.Of(pPlayer).FindPlayer(req.var_player_id());
	if (pTarget == NULL)
		return;

	const CameraControlType ctrlType = req.var_type();
	std::string machineId = req.var_machine_id().empty() ? pTarget->GetMachineId() : req.var_machine_id();
	const INT64 targetId = req.var_player_id();

	if (pTarget->GetDBIndex() == pPlayer->GetDBIndex())
	{
		CAMERA_CONTROL_RES res;
		res.set_var_code(Success);
		res.set_var_type(ctrlType);
		res.set_var_machine_id(machineId);
		res.set_var_player_id(targetId);
		SEND_TO_PLAYER(res, pTarget)
		return;
	}

	const INT64 viewerIndex = pPlayer->GetDBIndex();
	const std::string viewerEmail = pPlayer->m_Email;
	const INT64 ownerIndex = pTarget->GetDBIndex();
	Hub::PostDB(Client->GetMyDBTP(), [pTarget, ctrlType, machineId = std::move(machineId), targetId,
		viewerIndex, viewerEmail, ownerIndex](MongoDB& db)
	{
		bool canControl = false;
		if (!db.CheckCameraAccess(viewerIndex, viewerEmail, ownerIndex, machineId, canControl) || !canControl)
			return;
		CAMERA_CONTROL_RES res;
		res.set_var_code(Success);
		res.set_var_type(ctrlType);
		res.set_var_machine_id(machineId);
		res.set_var_player_id(targetId);
		SEND_TO_PLAYER(res, pTarget)
	});
}

// 등록 카메라 목록 (본인 카메라 + 가족 공유받은 카메라, 온라인 여부 및 배터리 % 포함)
// 조회 시 DB 구독 만료 여부를 재확인하여 만료 상태면 1대만 반환하고 만료 알림 플래그를 내려준다.
HUB_PACKET(CAMERA_LIST_REQ)
{
	const int dbQueueType = Client->GetMyDBTP();
	const std::string myEmail = pPlayer->m_Email;

	Hub::PostDB(dbQueueType, [Client, pPlayer, frontSid, dbQueueType, myEmail](MongoDB& db)
	{
		const INT64 dbIndex = pPlayer->GetDBIndex();
		auto activePurchases = db.GetPurchaseList(dbIndex);
		pPlayer->SetPurchaseList(activePurchases);

		const bool isPremium = pPlayer->IsPremium();
		const int maxCameras = pPlayer->GetMaxCameras();
		const int maxStreamMinutes = pPlayer->GetMaxStreamMinutes();

		bool subscriptionExpired = false;
		if (!isPremium)
		{
			auto subs = db.GetSubscriptionsForUser(dbIndex);
			if (!subs.empty())
			{
				subscriptionExpired = true;
				GooglePlayBilling::RefreshUserSubscriptionsIfNeeded(dbIndex, dbQueueType);
			}
		}

		CAMERA_LIST_RES res;
		res.set_var_code(Success);

		std::set<std::string> addedMachines;
		int totalCameraCount = 0;
		int ownAdded = 0;

		auto camList = db.RegCameraList(dbIndex, 20);
		for (const auto& cam : camList)
		{
			const std::string& mid = std::get<1>(cam);
			if (pPlayer->GetMachineId() == mid)
				continue;

			addedMachines.insert(mid);
			++totalCameraCount;

			const bool canAdd = (ownAdded < maxCameras) && (!subscriptionExpired || res.var_camera_size() < 1);
			if (!canAdd)
				continue;

			++ownAdded;
			auto caminfo = res.add_var_camera();
			caminfo->set_var_machine_name(std::get<2>(cam));
			caminfo->set_var_machine_id(mid);
			caminfo->set_var_is_shared(false);
			caminfo->set_var_can_control(true);

			auto player = CHANNELMGR.Of(pPlayer).FindPlayerByMachineId(mid);
			if (player != NULL)
			{
				caminfo->set_var_player_id(player->GetId());
				caminfo->set_var_ip(player->m_Ip);
				caminfo->set_var_battery(player->m_BatteryLevel.load());
			}
		}

		// 가족 공유받은 카메라 목록 추가 (구독 만료 상태면 전체 1대 제한 적용)
		if (!myEmail.empty())
		{
			auto sharedList = db.GetSharedCamerasForGuest(myEmail);
			for (const auto& sc : sharedList)
			{
				if (pPlayer->GetMachineId() == sc.machineId || addedMachines.count(sc.machineId) > 0)
					continue;
				addedMachines.insert(sc.machineId);
				++totalCameraCount;

				if (subscriptionExpired && res.var_camera_size() >= 1)
					continue;

				auto caminfo = res.add_var_camera();
				caminfo->set_var_machine_name(sc.machineName);
				caminfo->set_var_machine_id(sc.machineId);
				caminfo->set_var_is_shared(true);
				caminfo->set_var_can_control(sc.canControl);
				caminfo->set_var_owner_email(sc.ownerEmail);

				auto player = CHANNELMGR.Of(pPlayer).FindPlayerByMachineId(sc.machineId);
				if (player != NULL)
				{
					caminfo->set_var_player_id(player->GetId());
					caminfo->set_var_ip(player->m_Ip);
					caminfo->set_var_battery(player->m_BatteryLevel.load());
				}
			}
		}

		res.set_var_subscription_expired(subscriptionExpired);
		res.set_var_total_camera_count(totalCameraCount);
		res.set_var_is_premium(isPremium);
		res.set_var_max_cameras(maxCameras);
		res.set_var_max_stream_minutes(maxStreamMinutes);

		if (subscriptionExpired)
		{
			SYSLOG().Write("[HUB/billing] CAMERA_LIST_REQ subscription expired index=%lld totalCams=%d returned=%d\n",
				static_cast<long long>(dbIndex), totalCameraCount, res.var_camera_size());
		}

		REPLY(res);
	});
}

// 카메라 등록 (등급별 최대 카메라 수 제한 적용: 무료 1대, 프리미엄 5대)
HUB_PACKET(REG_CAMERA_REQ)
{
	std::string machineId = req.var_machine_id();
	std::string camName = req.var_cam_name();
	const int maxCameras = pPlayer->GetMaxCameras();

	Hub::PostDB(Client->GetMyDBTP(), [Client, pPlayer, frontSid, maxCameras,
		machineId = std::move(machineId),
		camName = std::move(camName)](MongoDB& db)
	{
		REG_CAMERA_RES res;
		res.set_var_cam_name(camName);
		res.set_var_machine_id(machineId);
		const int ret = db.RegisterCamera(pPlayer->GetDBIndex(), machineId, camName, maxCameras);
		if (ret == 0)
			res.set_var_code(Success);
		else if (ret == 2)
			res.set_var_code(CameraLimitExceeded);
		else
			res.set_var_code(DataBaseError);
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

// 스트림 중지: 대상 카메라(공유 시청자 포함) 및 본인 계정 세션에 알림
HUB_PACKET(STOP_STREAM_REQ)
{
	STOP_STREAM_RES res;
	res.set_var_code(Success);
	res.set_var_to_player_id(pPlayer->GetId());

	if (req.var_to_player_id() > 0)
	{
		PlayerPtr pCam = CHANNELMGR.Of(pPlayer).FindPlayer(req.var_to_player_id());
		if (pCam != NULL && pCam->GetDBIndex() != pPlayer->GetDBIndex())
			SEND_TO_PLAYER(res, pCam)
	}
	PLAYERMGR.BroadCast(res, pPlayer->GetDBIndex(), pPlayer->GetChannel());
}

// 기기 배터리 상태를 저장 + 대상 플레이어들에게 릴레이
HUB_PACKET(MACHINE_STATUS_REQ)
{
	pPlayer->m_BatteryLevel.store(req.var_battery());

	MACHINE_STATUS_RES res;
	res.set_var_battery(req.var_battery());

	for (const auto pid : req.var_to_player_id())
		SEND_TO_PLAYER(res, CHANNELMGR.Of(pPlayer).FindPlayer(pid))
}

// 시청자 → 카메라 양방향 음성(말하기) 릴레이 (프리미엄 전용, 소유자 또는 제어 가능 공유 게스트)
HUB_PACKET(TALK_AUDIO_REQ)
{
	if (!pPlayer->IsPremium())
		return;

	if (req.var_data().size() > 16384)
		return;

	PlayerPtr pTarget = CHANNELMGR.Of(pPlayer).FindPlayer(req.var_to_player_id());
	if (pTarget == NULL)
		return;

	auto forwardTalk = [](const PlayerPtr& target, INT64 fromId, int sampleRate, const std::string& pcm, bool end)
	{
		TALK_AUDIO_RES res;
		res.set_var_from_player_id(fromId);
		res.set_var_sample_rate(sampleRate);
		res.set_var_data(pcm);
		res.set_var_end(end);

		const std::string bytes = res.SerializeAsString();
		GSCLIENT_PTR pSession = SERVER.GetClient(target->GetPair());
		if (pSession && pSession->GetConnected() == TRUE)
		{
			pSession->GetTCPSocket()->WritePacketNoneCompress(static_cast<WORD>(res.id()), 0,
				reinterpret_cast<const BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()), target->GetFrontSid());
		}
	};

	if (pTarget->GetDBIndex() == pPlayer->GetDBIndex())
	{
		forwardTalk(pTarget, pPlayer->GetId(), req.var_sample_rate(), req.var_data(), req.var_end());
		return;
	}

	const INT64 viewerIndex = pPlayer->GetDBIndex();
	const std::string viewerEmail = pPlayer->m_Email;
	const INT64 ownerIndex = pTarget->GetDBIndex();
	const std::string machineId = pTarget->GetMachineId();
	const INT64 fromId = pPlayer->GetId();
	const int sampleRate = req.var_sample_rate();
	std::string pcm = req.var_data();
	const bool end = req.var_end();

	Hub::PostDB(Client->GetMyDBTP(), [pTarget, forwardTalk, viewerIndex, viewerEmail, ownerIndex, machineId,
		fromId, sampleRate, pcm = std::move(pcm), end](MongoDB& db)
	{
		bool canControl = false;
		if (!db.CheckCameraAccess(viewerIndex, viewerEmail, ownerIndex, machineId, canControl) || !canControl)
			return;
		forwardTalk(pTarget, fromId, sampleRate, pcm, end);
	});
}

// 클라이언트 FCM 푸시 토큰 등록 (MongoDB PUSH_TOKENS 저장)
HUB_PACKET(REGISTER_PUSH_TOKEN_REQ)
{
	std::string machineId = req.var_machine_id().empty() ? pPlayer->GetMachineId() : req.var_machine_id();
	std::string fcmToken = req.var_fcm_token();
	std::string platform = req.var_platform().empty() ? "android" : req.var_platform();

	if (machineId.empty() || fcmToken.empty() || fcmToken.size() > 1024)
	{
		REGISTER_PUSH_TOKEN_RES res;
		res.set_var_code(SystemError);
		REPLY(res);
		return;
	}

	const INT64 dbIndex = pPlayer->GetDBIndex();
	std::string email = pPlayer->m_Email;
	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, dbIndex,
		machineId = std::move(machineId),
		fcmToken = std::move(fcmToken),
		platform = std::move(platform),
		email = std::move(email)](MongoDB& db)
	{
		REGISTER_PUSH_TOKEN_RES res;
		const int ret = db.UpsertPushToken(dbIndex, machineId, fcmToken, platform, email);
		res.set_var_code(ret == 0 ? Success : DataBaseError);
		REPLY(res);
	});
}

// 카메라 → HUB 움직임/소리/배터리 부족 감지 알림: 본인 계정 온라인 기기 + 가족 공유 기기 + FCM 발송
HUB_PACKET(CAMERA_ALERT_REQ)
{
	const AlertEventType alertType = req.var_alert_type();
	if (alertType != AlertBatteryLow && !pPlayer->IsPremium())
		return;

	std::string machineId = req.var_machine_id().empty() ? pPlayer->GetMachineId() : req.var_machine_id();
	std::string camName = req.var_cam_name().empty() ? pPlayer->GetMachineName() : req.var_cam_name();
	const int level = req.var_level();
	const INT64 timestamp = req.var_timestamp();

	if (!AllowAlertCooldown(machineId, static_cast<int>(alertType)))
		return;

	CAMERA_ALERT_NTY nty;
	nty.set_var_machine_id(machineId);
	nty.set_var_cam_name(camName);
	nty.set_var_alert_type(alertType);
	nty.set_var_level(level);
	nty.set_var_timestamp(timestamp);

	const INT64 dbIndex = pPlayer->GetDBIndex();
	const DWORD channel = pPlayer->GetChannel();
	PLAYERMGR.BroadCast(nty, dbIndex, channel);

	SYSLOG().Write("[HUB/alert] Camera alert index=%lld machineId=%s type=%d level=%d\n",
		dbIndex, machineId.c_str(), static_cast<int>(alertType), level);

	Hub::PostDB(Client->GetMyDBTP(), [dbIndex, channel, nty,
		machineId = std::move(machineId),
		camName = std::move(camName),
		alertType, level](MongoDB& db) mutable
	{
		// 가족 공유 게스트의 온라인 기기에도 실시간 알림 전송
		auto guestEmails = db.GetSharedGuestEmails(dbIndex, machineId);
		if (!guestEmails.empty())
			PLAYERMGR.BroadCastByEmails(nty, guestEmails, channel);

		auto tokens = db.GetAccountPushTokens(dbIndex, machineId);
		if (!guestEmails.empty())
		{
			auto guestTokens = db.GetPushTokensForEmails(guestEmails, machineId);
			std::set<std::string> seen(tokens.begin(), tokens.end());
			for (auto& gt : guestTokens)
			{
				if (seen.insert(gt).second)
					tokens.push_back(std::move(gt));
			}
		}
		if (tokens.empty())
			return;

		Hub::PostHttp([tokens = std::move(tokens),
			machineId = std::move(machineId),
			camName = std::move(camName),
			alertType, level]()
		{
			SendFcmNotifications(tokens, machineId, camName, alertType, level);
		});
	});
}

// 카메라 표시 이름 변경
HUB_PACKET(RENAME_CAMERA_REQ)
{
	std::string machineId = req.var_machine_id();
	std::string newName = req.var_cam_name();
	if (machineId.empty() || newName.empty() || newName.size() > 64)
	{
		RENAME_CAMERA_RES res;
		res.set_var_code(SystemError);
		res.set_var_machine_id(machineId);
		res.set_var_cam_name(newName);
		REPLY(res);
		return;
	}

	const INT64 dbIndex = pPlayer->GetDBIndex();
	const DWORD channel = pPlayer->GetChannel();
	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, dbIndex, channel,
		machineId = std::move(machineId),
		newName = std::move(newName)](MongoDB& db)
	{
		RENAME_CAMERA_RES res;
		res.set_var_machine_id(machineId);
		res.set_var_cam_name(newName);
		const int ret = db.RenameCamera(dbIndex, machineId, newName);
		res.set_var_code(ret == 0 ? Success : DataBaseError);
		if (ret == 0)
		{
			auto camPlayer = PLAYERMGR.SearchByMachineId(channel, machineId);
			if (camPlayer != NULL && camPlayer->GetDBIndex() == dbIndex)
				camPlayer->SetMachineName(newName);
		}
		REPLY(res);
	});
}

// 가족 공유 추가 / 권한 변경
HUB_PACKET(SHARE_CAMERA_REQ)
{
	std::string machineId = req.var_machine_id();
	std::string guestEmail = req.var_guest_email();
	const bool canControl = req.var_can_control();

	if (machineId.empty() || guestEmail.empty() || guestEmail.size() > 128)
	{
		SHARE_CAMERA_RES res;
		res.set_var_code(SystemError);
		res.set_var_machine_id(machineId);
		res.set_var_guest_email(guestEmail);
		res.set_var_can_control(canControl);
		REPLY(res);
		return;
	}

	const INT64 ownerIndex = pPlayer->GetDBIndex();
	const std::string ownerEmail = pPlayer->m_Email;
	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, ownerIndex, ownerEmail,
		machineId = std::move(machineId),
		guestEmail = std::move(guestEmail),
		canControl](MongoDB& db)
	{
		SHARE_CAMERA_RES res;
		res.set_var_machine_id(machineId);
		res.set_var_guest_email(guestEmail);
		res.set_var_can_control(canControl);
		const int ret = db.ShareCamera(ownerIndex, ownerEmail, machineId, guestEmail, canControl);
		res.set_var_code(ret == 0 ? Success : (ret == 2 ? CameraLimitExceeded : SystemError));
		REPLY(res);
	});
}

// 가족 공유 해제 (소유자 해제 또는 게스트 자진 해제)
HUB_PACKET(UNSHARE_CAMERA_REQ)
{
	std::string machineId = req.var_machine_id();
	std::string guestEmail = req.var_guest_email();
	const INT64 reqIndex = pPlayer->GetDBIndex();
	const std::string reqEmail = pPlayer->m_Email;

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, reqIndex, reqEmail,
		machineId = std::move(machineId),
		guestEmail = std::move(guestEmail)](MongoDB& db)
	{
		UNSHARE_CAMERA_RES res;
		res.set_var_machine_id(machineId);
		res.set_var_guest_email(guestEmail);
		const int ret = db.UnshareCamera(reqIndex, reqEmail, machineId, guestEmail);
		res.set_var_code(ret == 0 ? Success : DataBaseError);
		REPLY(res);
	});
}

// 카메라별 가족 공유 구성원 목록 조회
HUB_PACKET(SHARE_LIST_REQ)
{
	std::string machineId = req.var_machine_id();
	const INT64 ownerIndex = pPlayer->GetDBIndex();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, ownerIndex,
		machineId = std::move(machineId)](MongoDB& db)
	{
		SHARE_LIST_RES res;
		res.set_var_code(Success);
		res.set_var_machine_id(machineId);

		auto shares = db.GetCameraShares(ownerIndex, machineId);
		for (const auto& s : shares)
		{
			auto item = res.add_var_shares();
			item->set_var_machine_id(s.machineId);
			item->set_var_guest_email(s.guestEmail);
			item->set_var_can_control(s.canControl);
			item->set_var_created_at(s.createdAtMs);
		}
		REPLY(res);
	});
}

#include "StdAfx.h"
#include "PacketRegistry.h"

// =====================================================================
// 카메라 / 스트림 패킷
//   AV_FRAME(H.264+AAC), BITMAP(JPEG, 구버전), AUDIO, CAMERA_WAKE_UP / CONTROL / LIST / REG / DEL,
//   STOP_STREAM, MACHINE_STATUS
// =====================================================================

using namespace google;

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
			// 시청자가 나갔으면 카메라에게 중지 요청 (BITMAP 경로와 동일)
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

// 구버전 JPEG 영상 릴레이. 대상이 없으면 송신자에게 STOP_STREAM_RES
HUB_PACKET(BITMAP_MESSAGE_REQ)
{
	BITMAP_MESSAGE_RES res;
	res.set_var_name(pPlayer->GetMachineName());
	res.set_var_width(req.var_width());
	res.set_var_height(req.var_height());

	for (const auto& msg : req.var_message())
		res.add_var_message(msg);

	for (const auto pid : req.var_to_player_id())
	{
		PlayerPtr pTarget = PLAYERMGR.Search(pid);
		if (pTarget != NULL)
		{
			SEND_TO_PLAYER(res, pTarget)
		}
		else
		{
			// 없으면 중지 요청
			STOP_STREAM_RES stop;
			stop.set_var_code(Success);
			stop.set_var_to_player_id(pid);
			REPLY(stop);
		}
	}
}

// 구버전 PCM 음성 릴레이
HUB_PACKET(AUDIO_MESSAGE_REQ)
{
	AUDIO_MESSAGE_RES res;

	for (const auto& msg : req.var_message())
		res.add_var_message(msg);

	res.set_var_name(pPlayer->m_Account.GetName());

	for (const auto pid : req.var_to_player_id())
		SEND_TO_PLAYER(res, PLAYERMGR.Search(pid))
}

// 카메라 기동: 대상 카메라와 요청자 양쪽에 전달
HUB_PACKET(CAMERA_WAKE_UP_REQ)
{
	PlayerPtr pTarget = PLAYERMGR.Search(req.var_to_player_id());
	if (pTarget == NULL)
		return;

	CAMERA_WAKE_UP_RES res;
	res.set_var_machine_id(req.var_machine_id());
	res.set_var_type(req.var_type());

	// 요청을 받은 대상 (카메라)
	res.set_var_to_player_id(pPlayer->GetId());
	SEND_TO_PLAYER(res, pTarget)

	// 요청한 대상: 뷰어 창을 띄울 타이밍
	res.set_var_to_player_id(pTarget->GetId());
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

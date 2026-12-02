#include "StdAfx.h"
#include "PacketRegistry.h"

// =====================================================================
// 방 패킷: CREATE / ENTER / LEAVE / LIST / PASS_THROUGH(채팅) / MPEG2TS
// =====================================================================

using namespace google;

// 방 생성 (DB + 메모리) 후 요청자 입장
HUB_PACKET_NOLOGIN(CREATE_ROOM_REQ)		// 비로그인이면 SystemError 응답을 주기 위해 NOLOGIN
{
	CREATE_ROOM_RES res;

	if (pPlayer == NULL || req.var_name().empty())
	{
		res.set_var_code(SystemError);
		REPLY(res);
		return;
	}

	std::string roomName = req.var_name();
	const INT64 userId = pPlayer->GetId();
	std::string userName = pPlayer->GetName();

	Hub::PostDB(Client->GetMyDBTP(), [Client, pPlayer, frontSid, userId,
		roomName = std::move(roomName),
		userName = std::move(userName)](MongoDB& db)
	{
		CREATE_ROOM_RES res;
		int ret = db.CreateRoom(roomName, userId, userName);
		if (ret == -1)
		{
			res.set_var_code(SystemError);
			REPLY(res);
			return;
		}

		ROOM_PTR RoomPtr = ROOMMGR.Create(ret, roomName);
		RoomPtr->m_Stock.Name = roomName;
		ROOMMGR.Add(RoomPtr, pPlayer);
		RoomPtr->InsertPlayer(pPlayer);

		res.set_var_room_id(RoomPtr->GetId());
		res.mutable_var_name()->assign(RoomPtr->m_Stock.Name);
		REPLY(res);

		RoomPtr->SendNewUserInfo(pPlayer, RoomPtr->GetId());
	});
}

// 방 입장: DB 등록, 기존 메시지 전달, 참여자 상호 알림
HUB_PACKET(ENTER_ROOM_REQ)
{
	ENTER_ROOM_RES res;

	ROOM_PTR existingRoom = ROOMMGR.Search(req.var_room_number());
	if (existingRoom == NULL)
	{
		res.set_var_code(SystemError);
		REPLY(res);
		return;
	}

	// 이미 입장 해 있다면
	if (existingRoom->FindPlayer(pPlayer) == TRUE)
	{
		res.set_var_room_id(existingRoom->GetId());
		res.set_var_name(existingRoom->m_Stock.Name.c_str());
		res.set_var_code(Duplicate_Enter_Room);
		REPLY(res);
		return;
	}

	const int roomId = existingRoom->GetId();
	const INT64 userId = pPlayer->GetId();
	std::string userName = pPlayer->GetName();

	Hub::PostDB(Client->GetMyDBTP(), [Client, pPlayer, frontSid, roomId, userId,
		userName = std::move(userName)](MongoDB& db)
	{
		ENTER_ROOM_RES res;
		ROOM_PTR targetRoom = ROOMMGR.Search(roomId);
		if (targetRoom == NULL)
		{
			res.set_var_code(SystemError);
			REPLY(res);
			return;
		}

		int ret = db.EnterRoom(roomId, userId, userName);
		if (ret != 0)
		{
			res.set_var_code(SystemError);
			REPLY(res);
			return;
		}

		targetRoom->GetMessageList(res.mutable_var_messages());
		targetRoom->InsertPlayer(pPlayer);

		res.set_var_room_id(roomId);
		res.set_var_name(targetRoom->m_Stock.Name.c_str());
		REPLY(res);

		// 새로 입장한 유저에게 방안의 유저 정보전송
		{
			std::vector<PlayerPtr> members = targetRoom->GetPlayerSnapshot();
			for (const auto& pMember : members)
			{
				NEW_USER_IN_ROOM_NTY nty;
				nty.set_var_type(0);
				RoomUserInfo* userinfo = nty.mutable_var_room_user();

				userinfo->set_var_index(pMember->GetId());
				userinfo->set_var_name(pMember->m_Account.GetName());
				userinfo->set_var_room_number(targetRoom->GetId());

				GSCLIENT_PTR pPair = SERVER.GetClient(pMember->GetFront());
				if (pPair == NULL)
					continue;

				SEND_PROTO_BUFFER(nty, pPair, pMember->GetFrontSid())
			}
		}

		// 방안의 유저들에게 새로운 유저 정보를 전송
		{
			NEW_USER_IN_ROOM_NTY nty;
			nty.set_var_type(1);
			RoomUserInfo* userinfo = nty.mutable_var_room_user();

			userinfo->set_var_index(pPlayer->GetId());
			userinfo->set_var_room_number(targetRoom->GetId());

			targetRoom->SendToAll(nty);
		}
	});
}

// 방 퇴장: DB 기록 후 메모리에서 퇴장
HUB_PACKET(LEAVE_ROOM_REQ)
{
	ROOM_PTR RoomPtr = ROOMMGR.Search(req.var_room_number());
	if (RoomPtr == NULL)
		return;

	const int roomId = RoomPtr->GetId();
	const INT64 userId = pPlayer->GetId();
	std::string userName = pPlayer->GetName();

	Hub::PostDB(Client->GetMyDBTP(), [pPlayer, roomId, userId,
		userName = std::move(userName)](MongoDB& db)
	{
		int ret = db.LeaveRoom(roomId, userId, userName);
		if (ret == -1)
			return;

		ROOMMGR.LeaveRoomPlayer(pPlayer, roomId, ret == 1);
	});
}

// 방 목록
HUB_PACKET(ROOM_LIST_REQ)
{
	ROOM_LIST_RES res;
	ROOMMGR.GetRoomList(res.mutable_var_room_list());
	REPLY(res);
}

// 방 채팅: 방 전체 브로드캐스트 + DB 비동기 저장 (빈 메시지 / 1024 바이트 초과 무시)
HUB_PACKET(ROOM_PASS_THROUGH_REQ)
{
	if (req.var_message().length() > 1024 || req.var_message().empty())
		return;

	ROOM_PTR RoomPtr = ROOMMGR.Search(req.var_room_number());
	if (RoomPtr == NULL)
		return;

	if (RoomPtr->FindPlayer(pPlayer) == FALSE)
		return;

	ROOM_PASS_THROUGH_RES res;
	auto pass_msg = res.add_var_messages();
	pass_msg->set_var_message(req.var_message());
	pass_msg->set_var_message_int(req.var_message_int());
	pass_msg->set_var_name(pPlayer->GetName());
	pass_msg->set_var_time(req.var_time());

	res.set_var_room_number(RoomPtr->GetId());
	RoomPtr->SendToAll(res);

	RoomPtr->AddRoomMessage(*pass_msg);

	const int roomId = RoomPtr->GetId();
	const INT64 userId = pPlayer->GetId();
	std::string userName = pPlayer->GetName();
	std::string msgText = req.var_message();

	Hub::PostDB(Client->GetMyDBTP(), [roomId, userId,
		userName = std::move(userName),
		msgText = std::move(msgText)](MongoDB& db)
	{
		std::time_t t = std::time(0);
		std::tm now;
		localtime_s(&now, &t);

		std::string timeStr;
		timeStr.append(std::to_string(now.tm_mon + 1));
		timeStr.append("/");
		timeStr.append(std::to_string(now.tm_mday));
		timeStr.append("/");
		timeStr.append(std::to_string(now.tm_year + 1900));
		timeStr.append(" ");
		timeStr.append(std::to_string(now.tm_hour));
		timeStr.append(":");
		timeStr.append(std::to_string(now.tm_min));
		timeStr.append(":");
		timeStr.append(std::to_string(now.tm_sec));

		db.AddRoomMessage(roomId, userId, userName, msgText, timeStr);
	});
}

// MPEG2-TS 스트림: 방 참여자 전체에 브로드캐스트, 방이 없으면 요청자에게 회신
HUB_PACKET(MPEG2TS_MESSAGE_REQ)
{
	MPEG2TS_MESSAGE_RES res;

	for (const auto& msg : req.var_message())
		res.add_var_message(msg);

	res.set_var_type(req.var_type());

	ROOM_PTR pPtr = ROOMMGR.Search(req.var_room_number());
	if (pPtr != NULL)
		pPtr->SendToAll(res, -1);
	else
		REPLY(res);
}

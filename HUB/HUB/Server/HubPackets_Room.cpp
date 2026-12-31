#include "StdAfx.h"
#include "PacketRegistry.h"
#include <chrono>
#include <map>
#include <mutex>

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
		auto& rooms = ROOMS_OF(pPlayer);
		int ret = db.CreateRoom(roomName, userId, userName, static_cast<int>(pPlayer->GetChannel()));
		if (ret == -1)
		{
			res.set_var_code(SystemError);
			REPLY(res);
			return;
		}

		ROOM_PTR RoomPtr = rooms.Create(ret, roomName);
		RoomPtr->m_Stock.Name = roomName;
		rooms.Add(RoomPtr, pPlayer);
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

	ROOM_PTR existingRoom = ROOMS_OF(pPlayer).Search(req.var_room_number());
	if (existingRoom == NULL || (existingRoom->IsMatchRoom() && !existingRoom->FindPlayer(pPlayer)))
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
		ROOM_PTR targetRoom = ROOMS_OF(pPlayer).Search(roomId);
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
				userinfo->set_var_name(pMember->GetName());
				userinfo->set_picture_uri(pMember->m_Account.GetPicture_url());
				userinfo->set_var_room_number(targetRoom->GetId());

				SEND_PROTO_BUFFER(nty, Client, frontSid)
			}
		}

		// 방안의 유저들에게 새로운 유저 정보를 전송
		{
			NEW_USER_IN_ROOM_NTY nty;
			nty.set_var_type(1);
			RoomUserInfo* userinfo = nty.mutable_var_room_user();

			userinfo->set_var_index(pPlayer->GetId());
			userinfo->set_var_name(pPlayer->GetName());
			userinfo->set_picture_uri(pPlayer->m_Account.GetPicture_url());
			userinfo->set_var_room_number(targetRoom->GetId());

			targetRoom->SendToAll(nty);
		}
	});
}

// 방 퇴장: DB 기록 후 메모리에서 퇴장
HUB_PACKET(LEAVE_ROOM_REQ)
{
	ROOM_PTR RoomPtr = ROOMS_OF(pPlayer).Search(req.var_room_number());
	if (RoomPtr == NULL)
		return;

	const int roomId = RoomPtr->GetId();
	if (RoomPtr->IsMatchRoom())
	{
		ROOMS_OF(pPlayer).LeaveRoomPlayer(pPlayer, roomId, true);
		return;
	}

	const INT64 userId = pPlayer->GetId();
	std::string userName = pPlayer->GetName();

	Hub::PostDB(Client->GetMyDBTP(), [pPlayer, roomId, userId,
		userName = std::move(userName)](MongoDB& db)
	{
		int ret = db.LeaveRoom(roomId, userId, userName);
		if (ret == -1)
			return;

		ROOMS_OF(pPlayer).LeaveRoomPlayer(pPlayer, roomId, ret == 1);
	});
}

// 방 목록
HUB_PACKET(ROOM_LIST_REQ)
{
	ROOM_LIST_RES res;
	if (req.has_watch_baduk_room())
	{
		const int roomId = req.watch_baduk_room();
		res.set_watched_baduk_room(roomId);
		auto room = ROOMS_OF(pPlayer).Search(roomId);
		std::string board;
		bool ended = false;
		int blackCaptures = 0, whiteCaptures = 0;
		if (!room || !room->CopyBadukForSpectator(board, ended, blackCaptures, whiteCaptures))
			res.set_var_code(SystemError);
		else
		{
			res.set_baduk_board(board);
			res.set_baduk_ended(ended);
			res.set_baduk_black_captures(blackCaptures);
			res.set_baduk_white_captures(whiteCaptures);
		}
		REPLY(res);
		return;
	}
	ROOMS_OF(pPlayer).GetRoomList(res.mutable_var_room_list());
#pragma region OMOK_FEATURE
	res.set_var_online_count(CHANNELMGR.Of(pPlayer).PlayerCount());
#pragma endregion OMOK_FEATURE
	REPLY(res);
}

namespace
{
	constexpr size_t MaxRoomPhotoBytes = 2 * 1024 * 1024;
	constexpr int MaxRoomPhotos = 5;
	constexpr size_t MaxRoomVideoBytes = 8 * 1024 * 1024;
	constexpr size_t RoomVideoChunkBytes = 48 * 1024;
	constexpr auto PhotoLabel = "[\xEC\x82\xAC\xEC\xA7\x84]";
	constexpr auto VideoLabel = "[\xEB\x8F\x99\xEC\x98\x81\xEC\x83\x81]";

	struct RoomVideoUpload
	{
		std::string bytes;
		size_t total;
		std::chrono::steady_clock::time_point touched;
	};

	std::mutex uploadMutex;
	std::map<std::tuple<int, INT64, std::string>, RoomVideoUpload> uploads;

	bool IsRoomPhoto(const std::string& photo)
	{
		return (photo.size() >= 4 && photo.compare(0, 3, "\xFF\xD8\xFF") == 0) ||
			(photo.size() >= 8 && photo.compare(0, 8, "\x89PNG\r\n\x1A\n") == 0) ||
			(photo.size() >= 12 && photo.compare(0, 4, "RIFF") == 0 && photo.compare(8, 4, "WEBP") == 0);
	}

	bool IsRoomVideoId(const std::string& id)
	{
		return id.size() == 32 && id.find_first_not_of("0123456789abcdef") == std::string::npos;
	}

	bool ReceiveRoomVideo(const ROOM_PASS_THROUGH_REQ& req, INT64 player, std::string& complete)
	{
		const auto& chunk = req.video_chunk();
		const size_t offset = req.video_offset();
		const size_t total = req.video_total();
		if (total < 12 || total > MaxRoomVideoBytes || offset >= total ||
			chunk.size() != (std::min)(RoomVideoChunkBytes, total - offset))
			return false;
		if (offset == 0 && chunk.compare(4, 4, "ftyp") != 0)
			return false;

		const auto now = std::chrono::steady_clock::now();
		const auto key = std::make_tuple(req.var_room_number(), player, req.video_id());
		std::lock_guard<std::mutex> lock(uploadMutex);
		for (auto it = uploads.begin(); it != uploads.end();)
			if (now - it->second.touched > std::chrono::minutes(2))
				it = uploads.erase(it);
			else
				++it;

		auto it = uploads.find(key);
		if (offset == 0)
		{
			if (it != uploads.end() || uploads.size() >= 12)
				return false;
			it = uploads.emplace(key, RoomVideoUpload{ {}, total, now }).first;
		}
		if (it == uploads.end() || it->second.total != total || it->second.bytes.size() != offset)
			return false;

		it->second.touched = now;
		it->second.bytes.append(chunk);
		if (it->second.bytes.size() == total)
		{
			complete = std::move(it->second.bytes);
			uploads.erase(it);
		}
		return true;
	}
}

HUB_PACKET(ROOM_PASS_THROUGH_REQ)
{
	ROOM_PTR room = ROOMS_OF(pPlayer).Search(req.var_room_number());
	if (!room || !room->FindPlayer(pPlayer))
		return;

	const int roomId = room->GetId();
	const INT64 userId = pPlayer->GetId();
	const auto& videoId = req.video_id();
	// 매칭 방은 DB 에 없으므로 DB 저장이 필요한 사진 / 동영상은 받지 않는다.
	if (room->IsMatchRoom() && (!videoId.empty() || req.photos_jpeg_size() != 0 || !req.image_jpeg_base64().empty()))
		return;
	if (!videoId.empty() && !IsRoomVideoId(videoId))
		return;

	if (req.fetch_video())
	{
		if (videoId.empty())
			return;
		Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, pPlayer, room, roomId, videoId](MongoDB& db)
		{
			if (!room->FindPlayer(pPlayer))
				return;
			const auto video = db.LoadRoomVideo(roomId, videoId);
			ROOM_PASS_THROUGH_RES res;
			res.set_var_room_number(roomId);
			res.set_video_id(videoId);
			if (video.empty())
			{
				res.set_var_code(SystemError);
				REPLY(res);
				return;
			}
			res.set_video_total(static_cast<uint32_t>(video.size()));
			for (size_t offset = 0; offset < video.size() && Client->GetConnected(); offset += RoomVideoChunkBytes)
			{
				res.set_video_offset(static_cast<uint32_t>(offset));
				res.set_video_chunk(video.data() + offset, (std::min)(RoomVideoChunkBytes, video.size() - offset));
				REPLY(res);
			}
		});
		return;
	}

	std::string video;
	if (!videoId.empty())
	{
		if (req.photos_jpeg_size() != 0 || !req.image_jpeg_base64().empty() ||
			!ReceiveRoomVideo(req, userId, video))
		{
			ROOM_PASS_THROUGH_RES error;
			error.set_var_code(SystemError);
			error.set_var_room_number(roomId);
			error.set_video_id(videoId);
			REPLY(error);
			return;
		}
		if (video.empty())
			return;
	}

	const auto& legacyImage = req.image_jpeg_base64();
	std::vector<std::string> photos;
	if (req.photos_jpeg_size() > MaxRoomPhotos || (!legacyImage.empty() && req.photos_jpeg_size() != 0))
		return;
	size_t photoBytes = 0;
	for (const auto& photo : req.photos_jpeg())
	{
		if (photo.size() > MaxRoomPhotoBytes - photoBytes || !IsRoomPhoto(photo))
			return;
		photoBytes += photo.size();
		photos.push_back(photo);
	}

	if (!legacyImage.empty() && (legacyImage.size() > 49152 || legacyImage.size() % 4 != 0 ||
		legacyImage.compare(0, 4, "/9j/") != 0 ||
		legacyImage.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != std::string::npos))
		return;

	bool hasPhoto = !photos.empty() || !legacyImage.empty();
	if (!hasPhoto && video.empty() &&
		(req.var_message().empty() || req.var_message().size() > 1024 || req.var_message().front() == '\x01'))
		return;

	ROOM_PASS_THROUGH_RES response;
	response.set_var_room_number(roomId);
	auto message = response.add_var_messages();
	message->set_var_name(pPlayer->GetName());
	message->set_picture_uri(pPlayer->m_Account.GetPicture_url());
	message->set_var_message(!video.empty() ? VideoLabel : hasPhoto ? PhotoLabel : req.var_message());
	message->set_var_message_int(req.var_message_int());
	message->set_var_time(req.var_time());
	for (const auto& photo : photos)
		message->add_photos_jpeg(photo);
	if (!legacyImage.empty())
		message->set_image_jpeg_base64(legacyImage);
	if (!video.empty())
		message->set_video_id(videoId);

	const bool hasMedia = hasPhoto || !video.empty();
	if (!hasMedia)
	{
		room->SendToAll(response);
		room->AddRoomMessage(*message);
		if (room->IsMatchRoom())
			return;
	}

	auto text = legacyImage.empty() ? message->var_message() : "\x01room-jpeg:" + legacyImage;
	const auto name = message->var_name();
	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, room, roomId, userId, name, videoId, hasMedia,
		text = std::move(text), photos = std::move(photos), video = std::move(video),
		response = std::move(response)](MongoDB& db)
	{
		std::time_t t = std::time(nullptr);
		std::tm now{};
		localtime_s(&now, &t);
		char time[24]{};
		std::strftime(time, sizeof(time), "%m/%d/%Y %H:%M:%S", &now);

		const int result = db.AddRoomMessage(roomId, userId, name, text, time, photos, videoId, video);
		if (!hasMedia)
			return;

		if (result == 0)
		{
			room->AddRoomMessage(response.var_messages(0));
			room->SendToAll(response);
		}
		else
		{
			ROOM_PASS_THROUGH_RES error;
			error.set_var_room_number(roomId);
			error.set_video_id(videoId);
			error.set_var_code(SystemError);
			REPLY(error);
		}
	});
}

// MPEG2-TS 스트림: 방 참여자 전체에 브로드캐스트, 방이 없으면 요청자에게 회신
HUB_PACKET(MPEG2TS_MESSAGE_REQ)
{
	MPEG2TS_MESSAGE_RES res;

	for (const auto& msg : req.var_message())
		res.add_var_message(msg);

	res.set_var_type(req.var_type());

	ROOM_PTR pPtr = ROOMS_OF(pPlayer).Search(req.var_room_number());
	if (pPtr != NULL)
		pPtr->SendToAll(res, -1);
	else
		REPLY(res);
}


namespace HubRoomMedia
{
    void SetUpPeer(const PlayerPtr& viewer, const PlayerPtr& source, int roomId);
}

HUB_PACKET(ROOM_CALL_REQ)
{
    const auto room = ROOMS_OF(pPlayer).Search(req.var_room_id());
    std::vector<PLAYER_PTR> peers;
    if (!room || !room->SetCallParticipation(pPlayer, req.var_join(), peers))
    {
        ROOM_CALL_STATE state;
        state.set_var_room_id(req.var_room_id());
        state.set_var_code(SystemError);
        REPLY(state);
        return;
    }
    room->PublishCallState(pPlayer);
    for (const auto& peer : peers)
    {
        HubRoomMedia::SetUpPeer(pPlayer, peer, req.var_room_id());
        HubRoomMedia::SetUpPeer(peer, pPlayer, req.var_room_id());
    }
}

HUB_PACKET(ROOM_AV_REQ)
{
    // This is already encoded media. Bound one packet before copying or relaying it.
    if (pBuffer->Length > 512 * 1024 || req.var_samples_size() == 0 ||
        req.var_samples_size() > 32 || req.var_width() < 1 || req.var_width() > 1280 ||
        req.var_height() < 1 || req.var_height() > 720)
        return;
    const auto room = ROOMS_OF(pPlayer).Search(req.var_room_id());
    if (!room)
        return;
    const auto recipients = room->CallRecipients(pPlayer);
    if (recipients.empty())
        return;

    ROOM_AV_RES res;
    res.set_var_room_id(req.var_room_id());
    res.set_var_from_player_id(pPlayer->GetId());
    res.set_var_width(req.var_width());
    res.set_var_height(req.var_height());
    res.set_var_rotation(req.var_rotation());
    res.mutable_var_samples()->Swap(req.mutable_var_samples());
    const auto bytes = res.SerializeAsString();
    for (const auto& peer : recipients)
    {
        if (peer->GetId() != req.var_to_player_id())
            continue;
        const auto session = SERVER.GetClient(peer->GetFront());
        if (session && session->GetConnected())
            session->GetTCPSocket()->WritePacketNoneCompress(res.id(), 0,
                reinterpret_cast<const BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()), peer->GetFrontSid());
    }
}

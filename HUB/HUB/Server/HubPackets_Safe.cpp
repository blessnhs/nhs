#include "StdAfx.h"
#include "PacketRegistry.h"
#include "GooglePlayBilling.h"
#include "SafeZones.h"
#include "CHANNEL.pb.h"
#include "SAFE.pb.h"
#include <bcrypt.h>
#include <cmath>
#include <map>
#include <mutex>
#pragma comment(lib, "bcrypt.lib")

// =====================================================================
// 자녀 안심앱 패킷: 가족 만들기, 초대 코드, 참여, 나가기, 위치 공유, 안심 구역, SOS, 푸시 알림
// 프로토콜은 PROTOCOL/SAFE.proto, DB 는 LIB/MongoDB/MongoDB_Safe.cpp
// =====================================================================

using namespace google;

// SAFE 채널로 로그인한 유저의 패킷만 처리한다. 다른 앱에서 온 것은 무시한다.
#define SAFE_CHANNEL_ONLY()	if (pPlayer->GetChannel() != ChannelSafe) return

namespace
{
	constexpr int InviteValidSeconds = 10 * 60;
	constexpr int MaxFamilyMembers = 10;
	constexpr size_t InviteCodeLength = 8;
	constexpr int MaxWrongCodes = 10;
	constexpr ULONGLONG WrongCodeWindowMs = 10 * 60 * 1000;
	constexpr INT64 MaxLocationAgeMs = 7LL * 24 * 60 * 60 * 1000;
	constexpr INT64 OldLocationMs = 10 * 60 * 1000;
	constexpr INT64 SosRepeatMs = 10 * 1000;
	constexpr int MaxZones = 10;
	constexpr int MinZoneRadius = 100;
	constexpr int MaxZoneRadius = 2000;
	constexpr size_t MaxZoneNameBytes = 60;
	constexpr size_t MaxPushTokenBytes = 512;

	// 헷갈리는 글자(0 O 1 I L)를 뺀 31자
	const char InviteLetters[] = "23456789ABCDEFGHJKMNPQRSTUVWXYZ";

	/** @brief 추측할 수 없는 초대 코드를 만듭니다. 난수를 얻지 못하면 빈 문자열. */
	std::string MakeInviteCode()
	{
		constexpr unsigned LetterCount = sizeof(InviteLetters) - 1;
		std::string code;
		while (code.size() < InviteCodeLength)
		{
			unsigned char byte = 0;
			if (BCryptGenRandom(NULL, &byte, 1, BCRYPT_USE_SYSTEM_PREFERRED_RNG) != 0)
				return std::string();
			if (byte < 256 / LetterCount * LetterCount)	// 나머지를 버려 글자마다 확률을 같게 한다
				code.push_back(InviteLetters[byte % LetterCount]);
		}
		return code;
	}

	/** @brief 입력한 코드의 공백과 줄표를 빼고 대문자로 바꿉니다. 형식이 틀리면 빈 문자열. */
	std::string NormalizeInviteCode(const std::string& raw)
	{
		std::string code;
		for (char c : raw)
		{
			if (c == ' ' || c == '-')
				continue;
			if (c >= 'a' && c <= 'z')
				c = static_cast<char>(c - 'a' + 'A');
			if (c == '\0' || strchr(InviteLetters, c) == NULL || code.size() == InviteCodeLength)
				return std::string();
			code.push_back(c);
		}
		return code.size() == InviteCodeLength ? code : std::string();
	}

	// 코드를 마구 넣어 보는 것을 막는다. 계정마다 10분에 10번까지만 틀릴 수 있다.
	class WrongCodeLimiter
	{
	public:
		bool Blocked(INT64 index)
		{
			std::lock_guard<std::mutex> lock(m_Lock);
			RemoveOld();
			const auto it = m_Tries.find(index);
			return it != m_Tries.end() && it->second.count >= MaxWrongCodes;
		}

		void AddWrong(INT64 index)
		{
			std::lock_guard<std::mutex> lock(m_Lock);
			RemoveOld();
			Tries& tries = m_Tries[index];
			if (tries.count++ == 0)
				tries.startedAt = GetTickCount64();
		}

	private:
		struct Tries
		{
			int count = 0;
			ULONGLONG startedAt = 0;
		};

		void RemoveOld()
		{
			const ULONGLONG now = GetTickCount64();
			for (auto it = m_Tries.begin(); it != m_Tries.end(); )
				it = now - it->second.startedAt >= WrongCodeWindowMs ? m_Tries.erase(it) : std::next(it);
		}

		std::mutex m_Lock;
		std::map<INT64, Tries> m_Tries;
	};

	WrongCodeLimiter g_WrongCodes;

	/** @brief 가족에게 구성이 바뀌었다고 알립니다. 요청한 본인은 응답을 받으므로 뺍니다. */
	void NotifyFamily(const std::vector<MongoDB::SafeMember>& members, INT64 exceptIndex)
	{
		SAFE_FAMILY_NTY nty;
		for (const auto& member : members)
			if (member.index != exceptIndex)
				PLAYERMGR.BroadCast(nty, member.index, ChannelSafe);
	}

	INT64 UtcNowMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
	}

	// 보호자나 자녀의 폰에 띄울 알림. 문구는 MSVC 에서도 UTF-8 이 되도록 u8 로 쓴다.
	struct Alert
	{
		SAFE_ALERT_KIND kind = SafeAlertInfo;
		std::string title;
		std::string body;
		std::string tag;	// 태그가 같은 알림은 폰에서 새것으로 바뀐다
	};

	web::json::value JsonText(const std::string& utf8)
	{
		return web::json::value::string(utility::conversions::to_string_t(utf8));
	}

	/** @brief 폰 한 대에 FCM 푸시를 보냅니다. 더는 쓸 수 없는 토큰이면 false. HTTP 워커에서만 부릅니다. */
	bool SendPush(const std::string& token, const Alert& alert)
	{
		const bool sos = alert.kind == SafeAlertSos;
		web::json::value root;
		auto& message = root[U("message")];
		message[U("token")] = JsonText(token);
		message[U("notification")][U("title")] = JsonText(alert.title);
		message[U("notification")][U("body")] = JsonText(alert.body);
		message[U("data")][U("kind")] = JsonText(std::to_string(alert.kind));
		message[U("data")][U("tag")] = JsonText(alert.tag);
		message[U("android")][U("priority")] = JsonText("HIGH");
		message[U("android")][U("ttl")] = JsonText(sos ? "86400s" : "3600s");
		message[U("android")][U("notification")][U("channel_id")] = JsonText(sos ? "sos" : "alerts");	// 앱의 Alerts.cs 와 같아야 한다
		message[U("android")][U("notification")][U("tag")] = JsonText(alert.tag);

		// 잠깐의 오류로 SOS 를 놓치지 않도록 한 번 더 보낸다.
		for (int attempt = 0; attempt < 2; ++attempt)
		{
			try
			{
				std::string projectId, accessToken, error;
				if (!GooglePlayBilling::AcquireFcmAccessToken(projectId, accessToken, error))
				{
					SYSLOG().Write("[HUB/safe] push not sent: %s\n", error.c_str());
					continue;
				}

				web::http::client::http_client_config config;
				config.set_timeout(utility::seconds(10));
				web::http::client::http_client client(U("https://fcm.googleapis.com"), config);
				web::http::http_request request(web::http::methods::POST);
				request.set_request_uri(utility::conversions::to_string_t("/v1/projects/" + projectId + "/messages:send"));
				request.headers().add(U("Authorization"), utility::conversions::to_string_t("Bearer " + accessToken));
				request.set_body(root);

				const auto status = client.request(request).get().status_code();
				if (status == web::http::status_codes::OK)
					return true;
				if (status == web::http::status_codes::NotFound)	// 앱을 지웠거나 로그아웃한 폰
					return false;
				SYSLOG().Write("[HUB/safe] push failed status=%u\n", static_cast<unsigned>(status));
			}
			catch (const std::exception& e)
			{
				SYSLOG().Write("[HUB/safe] push failed: %s\n", e.what());
			}
		}
		return true;
	}

	/** @brief 접속 중인 앱에는 바로, 그리고 모든 폰에 FCM 으로 알림을 보냅니다. */
	void SendAlert(MongoDB& db, int dbQueue, const std::vector<int64_t>& indexes, const Alert& alert)
	{
		SAFE_ALERT_NTY nty;
		nty.set_var_kind(alert.kind);
		nty.set_var_title(alert.title);
		nty.set_var_body(alert.body);
		nty.set_var_tag(alert.tag);
		for (const int64_t index : indexes)
			PLAYERMGR.BroadCast(nty, index, ChannelSafe);

		std::vector<std::string> tokens;
		if (db.SafeListPushTokens(indexes, tokens) != 0 || tokens.empty())
			return;
		Hub::PostHttp([tokens, alert, dbQueue]()
		{
			for (const auto& token : tokens)
				if (!SendPush(token, alert))
					Hub::PostDB(dbQueue, [token](MongoDB& db) { db.SafeRemovePushToken(token); });
		});
	}

	std::vector<int64_t> Parents(const std::vector<MongoDB::SafeMember>& members)
	{
		std::vector<int64_t> parents;
		for (const auto& member : members)
			if (member.role == SafeRoleParent)
				parents.push_back(member.index);
		return parents;
	}

	void FillSos(const MongoDB::SafeSos& from, SAFE_SOS* to)
	{
		to->set_var_state(static_cast<SAFE_SOS_STATE>(from.state));
		to->set_var_raised_at(from.raisedAtMs);
		to->set_var_seen_by(from.seenBy);
	}

	void FillZoneNames(const std::vector<MongoDB::SafeZone>& zones, const MongoDB::SafeZoneStates& states, SAFE_LOCATION* to)
	{
		for (const auto& zone : zones)
		{
			const auto state = states.find(zone.id);
			if (state != states.end() && state->second)
				to->add_var_zone_names(zone.name);
		}
	}

	/** @brief 앱이 보낸 안심 구역을 확인해 옮깁니다. 값이 이상하면 false. */
	bool ReadZone(const SAFE_ZONE& from, MongoDB::SafeZone& out)
	{
		if (from.var_name().empty() || from.var_name().size() > MaxZoneNameBytes ||
			!from.has_var_latitude() || !from.has_var_longitude() ||
			!(std::fabs(from.var_latitude()) <= 90) || !(std::fabs(from.var_longitude()) <= 180) ||
			from.var_radius() < MinZoneRadius || from.var_radius() > MaxZoneRadius)
			return false;
		out.name = from.var_name();
		out.latitude = from.var_latitude();
		out.longitude = from.var_longitude();
		out.radius = from.var_radius();
		return true;
	}

	void FillLocation(const MongoDB::SafeLocation& from, SAFE_LOCATION* to)
	{
		to->set_var_state(static_cast<SAFE_LOCATION_STATE>(from.state));
		if (from.measuredAtMs != 0)
		{
			to->set_var_latitude(from.latitude);
			to->set_var_longitude(from.longitude);
			to->set_var_accuracy(static_cast<float>(from.accuracy));
			to->set_var_measured_at(from.measuredAtMs);
		}
	}

	/** @brief 보고받은 위치를 확인해 옮깁니다. 값이 이상하면 false. */
	bool ReadLocation(const SAFE_LOCATION_REPORT_REQ& req, MongoDB::SafeLocation& out)
	{
		out.state = req.var_state();
		if (req.var_state() == SafeLocationOff && !req.has_var_latitude())
			return true;
		if ((req.var_state() != SafeLocationOn && req.var_state() != SafeLocationOff) || !req.has_var_latitude() || !req.has_var_longitude())
			return false;

		// NaN 은 모든 비교가 거짓이므로 이 조건에서 함께 걸러진다.
		if (!(std::fabs(req.var_latitude()) <= 90) || !(std::fabs(req.var_longitude()) <= 180) ||
			!(req.var_accuracy() >= 0 && req.var_accuracy() <= 1000000) ||
			req.var_age_ms() < 0 || req.var_age_ms() > MaxLocationAgeMs)
			return false;

		out.latitude = req.var_latitude();
		out.longitude = req.var_longitude();
		out.accuracy = req.var_accuracy();
		out.measuredAtMs = UtcNowMs() - req.var_age_ms();
		return true;
	}

	SAFE_RESULT JoinResult(int ret)
	{
		switch (ret)
		{
		case 0: return SafeOk;
		case 1: return SafeInviteInvalid;
		case 2: return SafeAlreadyInFamily;
		case 3: return SafeFamilyFull;
		default: return SafeDbError;
		}
	}
}

// 내 가족 조회 (60초 하트비트 겸용)
HUB_PACKET(SAFE_FAMILY_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index](MongoDB& db)
	{
		SAFE_FAMILY_RES res;
		MongoDB::SafeMember me;
		std::vector<MongoDB::SafeMember> members;
		std::vector<MongoDB::SafeZone> zones;
		const int ret = db.SafeFindMember(index, me);
		if (ret < 0 || (ret == 0 && db.SafeListMembers(me.familyId, members) != 0) ||
			(ret == 0 && me.role == SafeRoleParent && db.SafeListZones(me.familyId, zones) != 0))
		{
			res.set_var_result(SafeDbError);
			REPLY(res);
			return;
		}

		std::set<INT64> online;
		if (!members.empty())
			for (const auto& player : PLAYERMGR.ChannelPlayers(ChannelSafe))
				online.insert(player->GetDBIndex());

		res.set_var_result(SafeOk);
		res.set_var_my_role(static_cast<SAFE_ROLE>(me.role));
		for (const auto& member : members)
		{
			SAFE_MEMBER* info = res.add_var_members();
			info->set_var_index(member.index);
			info->set_var_role(static_cast<SAFE_ROLE>(member.role));
			info->set_var_name(member.name);
			info->set_var_online(online.count(member.index) != 0);
			info->set_var_joined_at(member.joinedAtMs);
			info->set_var_is_me(member.index == index);
			if (member.role == SafeRoleChild && (me.role == SafeRoleParent || member.index == index))
			{
				FillLocation(member.location, info->mutable_var_location());
				FillZoneNames(zones, member.zoneStates, info->mutable_var_location());
				FillSos(member.sos, info->mutable_var_sos());
			}
		}
		for (const auto& zone : zones)
		{
			SAFE_ZONE* info = res.add_var_zones();
			info->set_var_zone_id(zone.id);
			info->set_var_name(zone.name);
			info->set_var_latitude(zone.latitude);
			info->set_var_longitude(zone.longitude);
			info->set_var_radius(zone.radius);
		}
		REPLY(res);
	});
}

HUB_PACKET(SAFE_FAMILY_CREATE_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const std::string name = pPlayer->GetName();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, name](MongoDB& db)
	{
		const int ret = db.SafeCreateFamily(index, name);
		SAFE_FAMILY_CREATE_RES res;
		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeAlreadyInFamily : SafeDbError);
		REPLY(res);
	});
}

HUB_PACKET(SAFE_INVITE_CREATE_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const std::string name = pPlayer->GetName();
	const SAFE_ROLE role = req.var_role();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, name, role](MongoDB& db)
	{
		SAFE_INVITE_CREATE_RES res;
		res.set_var_role(role);

		MongoDB::SafeMember me;
		const int found = db.SafeFindMember(index, me);
		if (found != 0 || me.role != SafeRoleParent || (role != SafeRoleParent && role != SafeRoleChild))
		{
			res.set_var_result(found < 0 ? SafeDbError : SafeNotAllowed);
			REPLY(res);
			return;
		}

		MongoDB::SafeInvite invite;
		invite.familyId = me.familyId;
		invite.role = role;
		invite.createdBy = index;
		invite.inviterName = name;

		const std::string code = MakeInviteCode();
		if (code.empty() || db.SafeCreateInvite(code, invite, InviteValidSeconds) != 0)
			res.set_var_result(SafeDbError);
		else
		{
			res.set_var_result(SafeOk);
			res.set_var_invite_code(code);
			res.set_var_valid_seconds(InviteValidSeconds);
		}
		REPLY(res);
	});
}

// 누가 초대했는지 미리 확인. 자녀 앱이 동의 화면에 초대한 사람을 보여 준다.
HUB_PACKET(SAFE_INVITE_CHECK_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const std::string code = NormalizeInviteCode(req.var_invite_code());

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, code](MongoDB& db)
	{
		SAFE_INVITE_CHECK_RES res;
		if (g_WrongCodes.Blocked(index))
		{
			res.set_var_result(SafeTooManyTries);
			REPLY(res);
			return;
		}

		MongoDB::SafeInvite invite;
		const int ret = code.empty() ? 1 : db.SafeFindInvite(code, invite);
		if (ret == 1)
			g_WrongCodes.AddWrong(index);

		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeInviteInvalid : SafeDbError);
		if (ret == 0)
		{
			res.set_var_invite_code(code);
			res.set_var_inviter_name(invite.inviterName);
			res.set_var_role(static_cast<SAFE_ROLE>(invite.role));
		}
		REPLY(res);
	});
}

HUB_PACKET(SAFE_JOIN_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const std::string name = pPlayer->GetName();
	const std::string code = NormalizeInviteCode(req.var_invite_code());
	const bool consent = req.var_consent();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, name, code, consent](MongoDB& db)
	{
		SAFE_JOIN_RES res;
		if (g_WrongCodes.Blocked(index))
		{
			res.set_var_result(SafeTooManyTries);
			REPLY(res);
			return;
		}

		MongoDB::SafeInvite invite;
		int ret = code.empty() ? 1 : db.SafeFindInvite(code, invite);
		if (ret == 0 && invite.role == SafeRoleChild && !consent)
		{
			res.set_var_result(SafeConsentRequired);
			REPLY(res);
			return;
		}
		if (ret == 0)
			ret = db.SafeJoin(code, index, name, MaxFamilyMembers);
		if (ret == 1)
			g_WrongCodes.AddWrong(index);

		res.set_var_result(JoinResult(ret));
		REPLY(res);

		std::vector<MongoDB::SafeMember> members;
		if (ret == 0 && db.SafeListMembers(invite.familyId, members) == 0)
			NotifyFamily(members, index);
	});
}

HUB_PACKET(SAFE_LEAVE_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const INT64 target = req.has_var_index() ? req.var_index() : index;

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, target](MongoDB& db)
	{
		SAFE_LEAVE_RES res;
		MongoDB::SafeMember me;
		std::vector<MongoDB::SafeMember> members;
		const int found = db.SafeFindMember(index, me);
		if (found < 0 || (found == 0 && db.SafeListMembers(me.familyId, members) != 0))
		{
			res.set_var_result(SafeDbError);
			REPLY(res);
			return;
		}

		// 남을 내보내는 것은 부모가 같은 가족의 자녀에게만 할 수 있다.
		bool allowed = found == 0 && target == index;
		if (found == 0 && target != index && me.role == SafeRoleParent)
			for (const auto& member : members)
				if (member.index == target && member.role == SafeRoleChild)
					allowed = true;

		const int ret = allowed ? db.SafeLeave(target) : 1;
		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeNotAllowed : SafeDbError);
		REPLY(res);

		if (ret == 0)
			NotifyFamily(members, index);
	});
}

// 자녀 폰의 위치 보고. 저장하고, 접속 중인 부모에게 바로 알리고, 안심 구역을 드나들었으면 알림을 보낸다.
HUB_PACKET(SAFE_LOCATION_REPORT_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const int dbQueue = Client->GetMyDBTP();
	MongoDB::SafeLocation location;
	const bool valid = ReadLocation(req, location);

	Hub::PostDB(dbQueue, [Client, frontSid, index, dbQueue, location, valid](MongoDB& db)
	{
		MongoDB::SafeMember me;
		std::vector<MongoDB::SafeMember> members;
		std::vector<MongoDB::SafeZone> zones;
		std::vector<SafeZones::Event> events;
		bool wasOn = false;

		int ret = valid ? db.SafeFindMember(index, me) : 1;
		if (ret == 0 && (db.SafeListMembers(me.familyId, members) != 0 || db.SafeListZones(me.familyId, zones) != 0))
			ret = -1;
		if (ret == 0)
		{
			wasOn = me.location.state == SafeLocationOn;
			if (location.measuredAtMs != 0)
			{
				events = SafeZones::Update(zones, location.latitude, location.longitude, location.accuracy, me.zoneStates);
				me.location = location;
			}
			me.location.state = location.state;
			ret = db.SafeSetLocation(index, me.familyId, location, me.zoneStates);
		}

		SAFE_LOCATION_REPORT_RES res;
		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeNotAllowed : SafeDbError);
		REPLY(res);
		if (ret != 0)
			return;

		const std::vector<int64_t> parents = Parents(members);
		SAFE_LOCATION_NTY nty;
		nty.set_var_index(index);
		FillLocation(me.location, nty.mutable_var_location());
		FillZoneNames(zones, me.zoneStates, nty.mutable_var_location());
		for (const int64_t parent : parents)
			PLAYERMGR.BroadCast(nty, parent, ChannelSafe);

		// 인터넷이 끊겼다가 늦게 온 위치면 언제 일인지 덧붙인다.
		const INT64 ageMs = UtcNowMs() - location.measuredAtMs;
		const std::string late = ageMs < OldLocationMs ? std::string() :
			u8" (약 " + std::to_string(ageMs / 60000) + u8"분 전)";
		for (const auto& event : events)
		{
			Alert alert;
			alert.title = u8"안심 구역";
			alert.body = me.name + u8" 님이 '" + event.zoneName + (event.entered ? u8"'에 도착했습니다." : u8"'에서 나갔습니다.") + late;
			alert.tag = "zone-" + std::to_string(index) + "-" + event.zoneName;
			SendAlert(db, dbQueue, parents, alert);
		}

		if (wasOn && location.state == SafeLocationOff)
		{
			Alert alert;
			alert.title = u8"위치 공유 꺼짐";
			alert.body = me.name + u8" 님의 위치 공유가 꺼졌습니다. 다시 켜질 때까지 안심 구역 알림이 오지 않습니다.";
			alert.tag = "location-" + std::to_string(index);
			SendAlert(db, dbQueue, parents, alert);
		}
	});
}

HUB_PACKET(SAFE_ZONE_ADD_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	MongoDB::SafeZone zone;
	const bool valid = ReadZone(req.var_zone(), zone);

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, zone, valid](MongoDB& db) mutable
	{
		MongoDB::SafeMember me;
		int ret = db.SafeFindMember(index, me);
		if (ret == 0 && (!valid || me.role != SafeRoleParent))
			ret = 1;
		if (ret == 0)
		{
			zone.familyId = me.familyId;
			ret = db.SafeAddZone(zone, MaxZones);
		}

		SAFE_ZONE_ADD_RES res;
		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeNotAllowed : ret == 2 ? SafeZoneFull : SafeDbError);
		REPLY(res);

		std::vector<MongoDB::SafeMember> members;
		if (ret == 0 && db.SafeListMembers(me.familyId, members) == 0)
			NotifyFamily(members, index);
	});
}

HUB_PACKET(SAFE_ZONE_DELETE_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const std::string zoneId = req.var_zone_id();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, zoneId](MongoDB& db)
	{
		MongoDB::SafeMember me;
		int ret = db.SafeFindMember(index, me);
		if (ret == 0)
			ret = me.role == SafeRoleParent ? db.SafeDeleteZone(me.familyId, zoneId) : 1;

		SAFE_ZONE_DELETE_RES res;
		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeNotAllowed : SafeDbError);
		REPLY(res);

		std::vector<MongoDB::SafeMember> members;
		if (ret == 0 && db.SafeListMembers(me.familyId, members) == 0)
			NotifyFamily(members, index);
	});
}

// 자녀가 SOS 를 보냄. 부모가 확인할 때까지 켜져 있다.
HUB_PACKET(SAFE_SOS_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const int dbQueue = Client->GetMyDBTP();

	Hub::PostDB(dbQueue, [Client, frontSid, index, dbQueue](MongoDB& db)
	{
		MongoDB::SafeMember me;
		int ret = db.SafeFindMember(index, me);

		// 응답이 늦어 앱이 다시 보낸 것이면 부모에게 또 울리지 않는다.
		const bool repeated = ret == 0 && me.sos.state == SafeSosActive && UtcNowMs() - me.sos.raisedAtMs < SosRepeatMs;
		if (ret == 0 && !repeated)
			ret = db.SafeRaiseSos(index, SafeSosActive);

		SAFE_SOS_RES res;
		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeNotAllowed : SafeDbError);
		REPLY(res);

		std::vector<MongoDB::SafeMember> members;
		if (ret != 0 || repeated || db.SafeListMembers(me.familyId, members) != 0)
			return;
		SYSLOG().Write("[HUB/safe] SOS index=%lld\n", static_cast<long long>(index));

		Alert alert;
		alert.kind = SafeAlertSos;
		alert.title = u8"SOS";
		alert.body = me.name + u8" 님이 SOS를 보냈습니다. 눌러서 위치를 확인하세요.";
		alert.tag = "sos-" + std::to_string(index);
		SendAlert(db, dbQueue, Parents(members), alert);
		NotifyFamily(members, index);
	});
}

// 부모가 SOS 를 확인하거나, 자녀가 취소함. 상대편에게 알린다.
HUB_PACKET(SAFE_SOS_CLOSE_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const INT64 child = req.has_var_index() ? req.var_index() : index;
	const int dbQueue = Client->GetMyDBTP();

	Hub::PostDB(dbQueue, [Client, frontSid, index, child, dbQueue](MongoDB& db)
	{
		MongoDB::SafeMember me;
		std::vector<MongoDB::SafeMember> members;
		int ret = db.SafeFindMember(index, me);
		if (ret == 0 && db.SafeListMembers(me.familyId, members) != 0)
			ret = -1;

		const bool cancel = child == index;
		bool closed = false;
		if (ret == 0 && !cancel && me.role != SafeRoleParent)
			ret = 1;
		if (ret == 0)
		{
			// 켜진 SOS 가 없으면 다른 부모가 먼저 확인한 것이므로 성공으로 본다.
			const int done = db.SafeCloseSos(child, me.familyId, SafeSosActive, cancel ? SafeSosCancelled : SafeSosSeen, cancel ? std::string() : me.name);
			closed = done == 0;
			if (done < 0)
				ret = -1;
		}

		SAFE_SOS_CLOSE_RES res;
		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeNotAllowed : SafeDbError);
		REPLY(res);
		if (!closed)
			return;

		Alert alert;
		alert.tag = "sos-" + std::to_string(child);
		if (cancel)
		{
			alert.title = u8"SOS 취소";
			alert.body = me.name + u8" 님이 SOS를 취소했습니다.";
			SendAlert(db, dbQueue, Parents(members), alert);
		}
		else
		{
			alert.title = u8"SOS 확인됨";
			alert.body = me.name + u8" 님이 SOS를 확인했습니다.";
			SendAlert(db, dbQueue, std::vector<int64_t>(1, child), alert);
		}
		NotifyFamily(members, index);
	});
}

HUB_PACKET(SAFE_PUSH_TOKEN_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const std::string token = req.var_token();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, token](MongoDB& db)
	{
		SAFE_PUSH_TOKEN_RES res;
		if (token.empty() || token.size() > MaxPushTokenBytes)
			res.set_var_result(SafeNotAllowed);
		else
			res.set_var_result(db.SafeSavePushToken(index, token) == 0 ? SafeOk : SafeDbError);
		REPLY(res);
	});
}

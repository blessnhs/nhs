#include "StdAfx.h"
#include "PacketRegistry.h"
#include "CHANNEL.pb.h"
#include "SAFE.pb.h"
#include <bcrypt.h>
#include <cmath>
#include <map>
#include <mutex>
#pragma comment(lib, "bcrypt.lib")

// =====================================================================
// 자녀 안심앱 패킷: 가족 만들기, 초대 코드, 참여, 나가기, 위치 공유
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
		if (req.var_state() == SafeLocationOff)
			return true;
		if (req.var_state() != SafeLocationOn || !req.has_var_latitude() || !req.has_var_longitude())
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
		const int ret = db.SafeFindMember(index, me);
		if (ret < 0 || (ret == 0 && db.SafeListMembers(me.familyId, members) != 0))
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
				FillLocation(member.location, info->mutable_var_location());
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

// 자녀 폰의 위치 보고. 저장하고 접속 중인 부모에게 바로 알린다.
HUB_PACKET(SAFE_LOCATION_REPORT_REQ)
{
	SAFE_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	MongoDB::SafeLocation location;
	const bool valid = ReadLocation(req, location);

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, location, valid](MongoDB& db)
	{
		const int ret = valid ? db.SafeSetLocation(index, location) : 1;
		SAFE_LOCATION_REPORT_RES res;
		res.set_var_result(ret == 0 ? SafeOk : ret == 1 ? SafeNotAllowed : SafeDbError);
		REPLY(res);
		if (ret != 0)
			return;

		MongoDB::SafeMember me;
		std::vector<MongoDB::SafeMember> members;
		if (db.SafeFindMember(index, me) != 0 || db.SafeListMembers(me.familyId, members) != 0)
			return;

		SAFE_LOCATION_NTY nty;
		nty.set_var_index(index);
		FillLocation(me.location, nty.mutable_var_location());
		for (const auto& member : members)
			if (member.role == SafeRoleParent)
				PLAYERMGR.BroadCast(nty, member.index, ChannelSafe);
	});
}

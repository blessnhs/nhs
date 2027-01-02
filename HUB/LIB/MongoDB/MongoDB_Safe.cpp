// 자녀 안심앱(SAFE 채널)의 가족, 초대 코드, 위치, 안심 구역, SOS, 푸시 토큰. 컬렉션 구조는 MongoDB.h 의 SAFE_FEATURE 참고

#include "pch.h"
#include "framework.h"
#include "MongoDB.h"

#include <mongocxx/exception/operation_exception.hpp>
#include <mongocxx/options/find.hpp>

mongocxx::pool& SharedMongoPool();	// MongoDB.cpp

using bsoncxx::builder::basic::kvp;
using bsoncxx::builder::basic::make_document;

namespace
{
	constexpr int RoleParent = 1;
	constexpr int RoleChild = 2;
	constexpr int DuplicateKeyError = 11000;

	int64_t NowMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
	}

	std::string ReadString(const bsoncxx::document::view& doc, const char* key)
	{
		const auto value = doc[key];
		return value && value.type() == bsoncxx::type::k_utf8 ? std::string(value.get_utf8().value) : std::string();
	}

	int64_t ReadInt64(const bsoncxx::document::view& doc, const char* key, int64_t missing)
	{
		const auto value = doc[key];
		return value && value.type() == bsoncxx::type::k_int64 ? value.get_int64().value : missing;
	}

	int ReadInt32(const bsoncxx::document::view& doc, const char* key)
	{
		const auto value = doc[key];
		return value && value.type() == bsoncxx::type::k_int32 ? value.get_int32().value : 0;
	}

	double ReadDouble(const bsoncxx::document::view& doc, const char* key)
	{
		const auto value = doc[key];
		return value && value.type() == bsoncxx::type::k_double ? value.get_double().value : 0;
	}

	MongoDB::SafeMember ReadMember(const bsoncxx::document::view& doc)
	{
		MongoDB::SafeMember member;
		member.index = ReadInt64(doc, "_id", -1);
		member.familyId = ReadString(doc, "FamilyId");
		member.role = ReadInt32(doc, "Role");
		member.name = ReadString(doc, "Name");
		member.joinedAtMs = ReadInt64(doc, "JoinedAtMs", 0);
		member.location.state = ReadInt32(doc, "LocationState");
		member.location.latitude = ReadDouble(doc, "Latitude");
		member.location.longitude = ReadDouble(doc, "Longitude");
		member.location.accuracy = ReadDouble(doc, "Accuracy");
		member.location.measuredAtMs = ReadInt64(doc, "LocatedAtMs", 0);
		member.sos.state = ReadInt32(doc, "SosState");
		member.sos.raisedAtMs = ReadInt64(doc, "SosAtMs", 0);
		member.sos.seenBy = ReadString(doc, "SosSeenBy");
		const auto zones = doc["ZoneStates"];
		if (zones && zones.type() == bsoncxx::type::k_document)
			for (const auto& zone : zones.get_document().value)
				if (zone.type() == bsoncxx::type::k_bool)
					member.zoneStates[std::string(zone.key())] = zone.get_bool().value;
		return member;
	}

	MongoDB::SafeInvite ReadInvite(const bsoncxx::document::view& doc)
	{
		MongoDB::SafeInvite invite;
		invite.familyId = ReadString(doc, "FamilyId");
		invite.role = ReadInt32(doc, "Role");
		invite.createdBy = ReadInt64(doc, "CreatedBy", -1);
		invite.inviterName = ReadString(doc, "InviterName");
		return invite;
	}

	bsoncxx::document::value ValidInviteFilter(const std::string& code)
	{
		return make_document(kvp("_id", code), kvp("ExpiresAtMs", make_document(kvp("$gt", NowMs()))));
	}

	// _id 가 계정 번호라서, 한 계정이 동시에 두 가족에 들어가려 하면 나중 것이 실패한다.
	// 0 = 성공, 1 = 이미 가족이 있음
	int InsertMember(mongocxx::database& db, int64_t index, const std::string& familyId, int role, const std::string& name)
	{
		try
		{
			db["SAFE_MEMBERS"].insert_one(make_document(
				kvp("_id", index),
				kvp("FamilyId", familyId),
				kvp("Role", role),
				kvp("Name", name),
				kvp("JoinedAtMs", NowMs())));
			return 0;
		}
		catch (const mongocxx::operation_exception& e)
		{
			if (e.code().value() == DuplicateKeyError)
				return 1;
			throw;
		}
	}

	int64_t CountParents(mongocxx::database& db, const std::string& familyId)
	{
		return db["SAFE_MEMBERS"].count_documents(make_document(kvp("FamilyId", familyId), kvp("Role", RoleParent)));
	}

	int LogFailure(const char* where)
	{
		try
		{
			throw;
		}
		catch (const std::exception& e)
		{
			printf("exception %s: %s\n", where, e.what());
		}
		catch (...)
		{
			printf("exception %s\n", where);
		}
		return -1;
	}
}

int MongoDB::SafeFindMember(int64_t index, SafeMember& out)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		const auto doc = db["SAFE_MEMBERS"].find_one(make_document(kvp("_id", index)));
		if (!doc)
			return 1;
		out = ReadMember(doc->view());
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeFindMember");
	}
}

int MongoDB::SafeListMembers(const std::string& familyId, std::vector<SafeMember>& out)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		mongocxx::options::find options;
		options.sort(make_document(kvp("JoinedAtMs", 1)));
		for (const auto& doc : db["SAFE_MEMBERS"].find(make_document(kvp("FamilyId", familyId)), options))
			out.push_back(ReadMember(doc));
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeListMembers");
	}
}

int MongoDB::SafeCreateFamily(int64_t index, const std::string& name)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		return InsertMember(db, index, bsoncxx::oid().to_string(), RoleParent, name);
	}
	catch (...)
	{
		return LogFailure("SafeCreateFamily");
	}
}

int MongoDB::SafeCreateInvite(const std::string& code, const SafeInvite& invite, int validSeconds)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		auto invites = db["SAFE_INVITES"];

		// 같은 사람의 이전 코드와, 아무도 쓰지 않고 지난 코드를 함께 지운다.
		invites.delete_many(make_document(kvp("CreatedBy", invite.createdBy)));
		invites.delete_many(make_document(kvp("ExpiresAtMs", make_document(kvp("$lte", NowMs())))));

		invites.insert_one(make_document(
			kvp("_id", code),
			kvp("FamilyId", invite.familyId),
			kvp("Role", invite.role),
			kvp("CreatedBy", invite.createdBy),
			kvp("InviterName", invite.inviterName),
			kvp("ExpiresAtMs", NowMs() + static_cast<int64_t>(validSeconds) * 1000)));
		return 0;
	}
	catch (const mongocxx::operation_exception& e)
	{
		if (e.code().value() == DuplicateKeyError)
			return 1;
		return LogFailure("SafeCreateInvite");
	}
	catch (...)
	{
		return LogFailure("SafeCreateInvite");
	}
}

int MongoDB::SafeFindInvite(const std::string& code, SafeInvite& out)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		const auto doc = db["SAFE_INVITES"].find_one(ValidInviteFilter(code));
		if (!doc)
			return 1;
		out = ReadInvite(doc->view());
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeFindInvite");
	}
}

int MongoDB::SafeJoin(const std::string& code, int64_t index, const std::string& name, int maxMembers)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		auto members = db["SAFE_MEMBERS"];
		auto invites = db["SAFE_INVITES"];

		// 참여할 수 없는 경우에는 코드를 쓰지 않고 남겨 둔다.
		if (members.find_one(make_document(kvp("_id", index))))
			return 2;
		const auto found = invites.find_one(ValidInviteFilter(code));
		if (!found)
			return 1;
		const SafeInvite invite = ReadInvite(found->view());
		if (members.count_documents(make_document(kvp("FamilyId", invite.familyId))) >= maxMembers)
			return 3;

		// 두 사람이 동시에 같은 코드를 써도 지우는 데 성공한 한 명만 참여한다.
		const auto used = invites.delete_one(ValidInviteFilter(code));
		if (!used || used->deleted_count() != 1)
			return 1;
		if (InsertMember(db, index, invite.familyId, invite.role, name) != 0)
			return 2;

		// 참여하는 사이에 마지막 부모가 나가 가족이 없어졌으면 되돌린다.
		if (CountParents(db, invite.familyId) == 0)
		{
			members.delete_one(make_document(kvp("_id", index), kvp("FamilyId", invite.familyId)));
			return 1;
		}
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeJoin");
	}
}

int MongoDB::SafeLeave(int64_t index)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		auto members = db["SAFE_MEMBERS"];
		const auto removed = members.find_one_and_delete(make_document(kvp("_id", index)));
		if (!removed)
			return 1;

		const std::string familyId = ReadString(removed->view(), "FamilyId");
		db["SAFE_INVITES"].delete_many(make_document(kvp("CreatedBy", index)));
		if (CountParents(db, familyId) == 0)
		{
			db["SAFE_INVITES"].delete_many(make_document(kvp("FamilyId", familyId)));
			db["SAFE_ZONES"].delete_many(make_document(kvp("FamilyId", familyId)));
			members.delete_many(make_document(kvp("FamilyId", familyId)));
		}
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeLeave");
	}
}

int MongoDB::SafeSetLocation(int64_t index, const std::string& familyId, const SafeLocation& location, const SafeZoneStates& zoneStates)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];

		bsoncxx::builder::basic::document fields;
		fields.append(kvp("LocationState", location.state));
		if (location.measuredAtMs != 0)
		{
			fields.append(
				kvp("Latitude", location.latitude),
				kvp("Longitude", location.longitude),
				kvp("Accuracy", location.accuracy),
				kvp("LocatedAtMs", location.measuredAtMs));

			bsoncxx::builder::basic::document states;
			for (const auto& zone : zoneStates)
				states.append(kvp(zone.first, zone.second));
			fields.append(kvp("ZoneStates", states.extract()));
		}

		// 새 문서를 만들지 않으므로, 가족에서 나가는 순간에 온 보고가 위치를 남기지 않는다.
		const auto result = db["SAFE_MEMBERS"].update_one(
			make_document(kvp("_id", index), kvp("FamilyId", familyId), kvp("Role", RoleChild)),
			make_document(kvp("$set", fields.extract())));
		return result && result->matched_count() == 1 ? 0 : 1;
	}
	catch (...)
	{
		return LogFailure("SafeSetLocation");
	}
}

int MongoDB::SafeListZones(const std::string& familyId, std::vector<SafeZone>& out)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		mongocxx::options::find options;
		options.sort(make_document(kvp("_id", 1)));
		for (const auto& doc : db["SAFE_ZONES"].find(make_document(kvp("FamilyId", familyId)), options))
		{
			SafeZone zone;
			zone.id = ReadString(doc, "_id");
			zone.familyId = familyId;
			zone.name = ReadString(doc, "Name");
			zone.latitude = ReadDouble(doc, "Latitude");
			zone.longitude = ReadDouble(doc, "Longitude");
			zone.radius = ReadInt32(doc, "Radius");
			out.push_back(zone);
		}
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeListZones");
	}
}

int MongoDB::SafeAddZone(const SafeZone& zone, int maxZones)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		auto zones = db["SAFE_ZONES"];
		if (zones.count_documents(make_document(kvp("FamilyId", zone.familyId))) >= maxZones)
			return 2;

		const std::string id = bsoncxx::oid().to_string();
		zones.insert_one(make_document(
			kvp("_id", id),
			kvp("FamilyId", zone.familyId),
			kvp("Name", zone.name),
			kvp("Latitude", zone.latitude),
			kvp("Longitude", zone.longitude),
			kvp("Radius", zone.radius)));

		// 추가하는 사이에 마지막 부모가 나가 가족이 없어졌으면 되돌린다.
		if (CountParents(db, zone.familyId) == 0)
		{
			zones.delete_one(make_document(kvp("_id", id)));
			return 1;
		}
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeAddZone");
	}
}

int MongoDB::SafeDeleteZone(const std::string& familyId, const std::string& zoneId)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		db["SAFE_ZONES"].delete_one(make_document(kvp("_id", zoneId), kvp("FamilyId", familyId)));
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeDeleteZone");
	}
}

int MongoDB::SafeRaiseSos(int64_t index, int state)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		const auto result = db["SAFE_MEMBERS"].update_one(
			make_document(kvp("_id", index), kvp("Role", RoleChild)),
			make_document(kvp("$set", make_document(
				kvp("SosState", state), kvp("SosAtMs", NowMs()), kvp("SosSeenBy", "")))));
		return result && result->matched_count() == 1 ? 0 : 1;
	}
	catch (...)
	{
		return LogFailure("SafeRaiseSos");
	}
}

int MongoDB::SafeCloseSos(int64_t index, const std::string& familyId, int activeState, int newState, const std::string& seenBy)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		const auto result = db["SAFE_MEMBERS"].update_one(
			make_document(kvp("_id", index), kvp("FamilyId", familyId), kvp("SosState", activeState)),
			make_document(kvp("$set", make_document(kvp("SosState", newState), kvp("SosSeenBy", seenBy)))));
		return result && result->matched_count() == 1 ? 0 : 1;
	}
	catch (...)
	{
		return LogFailure("SafeCloseSos");
	}
}

int MongoDB::SafeSavePushToken(int64_t index, const std::string& token)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		mongocxx::options::update options;
		options.upsert(true);

		// _id 가 토큰이라서, 한 폰에서 다른 계정으로 로그인하면 그 계정으로 옮겨진다.
		db["SAFE_PUSH_TOKENS"].update_one(
			make_document(kvp("_id", token)),
			make_document(kvp("$set", make_document(kvp("INDEX", index), kvp("UpdatedAtMs", NowMs())))),
			options);
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeSavePushToken");
	}
}

int MongoDB::SafeListPushTokens(const std::vector<int64_t>& indexes, std::vector<std::string>& out)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		for (const int64_t index : indexes)
			for (const auto& doc : db["SAFE_PUSH_TOKENS"].find(make_document(kvp("INDEX", index))))
				out.push_back(ReadString(doc, "_id"));
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeListPushTokens");
	}
}

int MongoDB::SafeRemovePushToken(const std::string& token)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		db["SAFE_PUSH_TOKENS"].delete_one(make_document(kvp("_id", token)));
		return 0;
	}
	catch (...)
	{
		return LogFailure("SafeRemovePushToken");
	}
}

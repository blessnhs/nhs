// MongoDB.cpp : Defines the functions for the static library.
//

#include "pch.h"
#include "framework.h"
#include "MongoDB.h"

#define _CRT_SECURE_NO_WARNINGS

#pragma comment(lib, "Rpcrt4.lib")

#include <array>
#include <bsoncxx/builder/basic/array.hpp>
#include <memory>
#include <mutex>
#include <mongocxx/options/update.hpp>

using bsoncxx::builder::stream::close_array;
using bsoncxx::builder::stream::close_document;
using bsoncxx::builder::stream::document;
using bsoncxx::builder::stream::finalize;
using bsoncxx::builder::stream::open_array;
using bsoncxx::builder::stream::open_document;
using bsoncxx::builder::basic::kvp;
using bsoncxx::builder::basic::make_document;

namespace
{
	std::mutex& PoolInitMutex()
	{
		static std::mutex mtx;
		return mtx;
	}

	std::string& ConfiguredUri()
	{
		static std::string uri = "mongodb://localhost:27017/?minPoolSize=4&maxPoolSize=32";
		return uri;
	}

	std::unique_ptr<mongocxx::pool>& PoolInstance()
	{
		static std::unique_ptr<mongocxx::pool> pool;
		return pool;
	}

	mongocxx::pool& GetPool()
	{
		static mongocxx::instance instance{};

		std::lock_guard<std::mutex> lock(PoolInitMutex());
		auto& pool = PoolInstance();
		if (!pool)
			pool = std::make_unique<mongocxx::pool>(mongocxx::uri(ConfiguredUri()));
		return *pool;
	}
}

void MongoDB::ConfigurePool(const std::string& uri)
{
	if (uri.empty())
		return;

	std::lock_guard<std::mutex> lock(PoolInitMutex());
	if (!PoolInstance())
		ConfiguredUri() = uri;
}

using namespace std;

#include <chrono>  // chrono::system_clock
#include <ctime>   // localtime
#include <sstream> // stringstream
#include <iomanip> // put_time
#include <string>  // string



// 다른 구현 파일(MongoDB_Safe.cpp, MongoDB_Quiz.cpp)이 같은 커넥션 풀을 쓰기 위한 함수
mongocxx::pool& SharedMongoPool()
{
	return GetPool();
}

void MongoDB::CreateIndex()
{
	//디비에서하기로함
	/*{
		mongocxx::collection collection = db["ACCOUNT"];

		auto index_specification1 = document{} << "Name" << 1 << finalize;
		collection.create_index(std::move(index_specification1));
	}

	{
		mongocxx::collection collection = db["CONCURRENTUSER"];

		auto index_specification1 = document{} << "INDEX" << 1 << finalize;
		collection.create_index(std::move(index_specification1));
	}*/
}


	//버전 정보를 가져온다.
double MongoDB::ProcedureVersion(int type)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection collection = db["VERSION"];
		bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
			collection.find_one(document{} << "type" << type << finalize);
		if (maybe_result)
		{
			auto view = maybe_result->view()["value"];

			auto strview = view.get_utf8().value;
			string version = strview.to_string();

			double lol = atof(version.c_str());

			return lol;
		}
	}
	catch (...)
	{
		printf("exception ProcedureVersion \n");
	}

	return 0;
}


bool MongoDB::IsExistNickName(const std::string& name, int64_t Index)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		auto collection = db["ACCOUNT"];

		bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
			collection.find_one(document{}
				<< "Name" << name
#pragma region OMOK_FEATURE
				<< "INDEX" << bsoncxx::builder::stream::open_document << "$ne" << Index << bsoncxx::builder::stream::close_document
#pragma endregion OMOK_FEATURE
				<< finalize);
		if (!maybe_result)
		{
			//닉네임이 없다.

			auto serverQuery = db["ACCOUNT"].update_one(
				make_document(kvp("INDEX", Index)),
				make_document(
					kvp("$set", make_document(kvp("Name", name)))));

			if (!serverQuery)
			{
				printf("IsExistNickName  Index %I64d query failed \n", Index);
				return false;
			}

			return true;
		}

		return false;
	}
	catch (...)
	{
		printf("exception IsExistNickName \n");
		return false;
	}
}



std::list<tuple<__int64, string, string>> MongoDB::NoticeInfoInfo()
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		std::list<tuple<__int64, string, string>> list;
		auto collection = db["NOTICE"];

		auto order = bsoncxx::builder::stream::document{} << "reg-time" << -1 << bsoncxx::builder::stream::finalize;

		auto opts = mongocxx::options::find{};
		opts.sort(order.view());
		opts.limit(100);

		auto cursor = collection.find({}, opts);

		int irank = 1;

		for (auto doc : cursor)
		{
			auto index = doc["index"].get_int64();
			auto content = doc["content"].get_utf8().value;
			auto time = doc["reg-time"].get_utf8().value;

			list.push_back(tuple<__int64, string, string>(index, content, time));
		}

		return list;
	}
	catch (...)
	{

		printf("exception NoticeInfoInfo \n");
		return std::list<tuple<__int64, string, string>>();
	}
}

std::list<tuple<INT64, string, string>> MongoDB::RegCameraList(int64_t INDEX,int count)
{

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		std::list<tuple<__int64, string, string>> list;
		auto collection = db["CAMERA"];

		auto order = bsoncxx::builder::stream::document{} << "reg-time" << -1 << bsoncxx::builder::stream::finalize;

		auto opts = mongocxx::options::find{ };
		opts.sort(order.view());
		opts.limit(count);

		auto cursor = collection.find({ document{} << "INDEX" << INDEX << finalize }, opts);

		int irank = 1;

		for (auto doc : cursor)
		{
			auto index = doc["INDEX"].get_int64();
			auto machineid = doc["MachineId"].get_utf8().value;
			auto machinename = doc["MachineName"].get_utf8().value;

			list.push_back(tuple<__int64, string, string>(index, machineid, machinename));
		}

		return list;
	}
	catch (const std::exception& e)
	{
		printf("exception RegCameraList: %s\n", e.what());
		return std::list<tuple<__int64, string, string>>();
	}
	catch (...)
	{
		printf("exception RegCameraList\n");
		return std::list<tuple<__int64, string, string>>();
	}
}

namespace
{
	int64_t CurrentEpochMs()
	{
		return std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::system_clock::now().time_since_epoch()).count();
	}

	bool IsSubscriptionEntitled(const std::string& state, int64_t expiryTimeMs, int64_t nowMs)
	{
		if (expiryTimeMs <= nowMs)
			return false;
		return state == "SUBSCRIPTION_STATE_ACTIVE" ||
			state == "SUBSCRIPTION_STATE_IN_GRACE_PERIOD" ||
			state == "SUBSCRIPTION_STATE_CANCELED";
	}

	std::string NormalizeEmail(const std::string& raw)
	{
		size_t start = 0;
		while (start < raw.size() && (raw[start] == ' ' || raw[start] == '\t' || raw[start] == '\r' || raw[start] == '\n'))
			++start;
		size_t end = raw.size();
		while (end > start && (raw[end - 1] == ' ' || raw[end - 1] == '\t' || raw[end - 1] == '\r' || raw[end - 1] == '\n'))
			--end;
		std::string out;
		out.reserve(end - start);
		for (size_t i = start; i < end; ++i)
		{
			char c = raw[i];
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c - 'A' + 'a');
			out.push_back(c);
		}
		return out;
	}
}

int MongoDB::DeleteCamera(int64_t INDEX, const std::string& machine_id)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection collection = db["CAMERA"];
		collection.delete_many(document{} << "INDEX" << INDEX << "MachineId" << machine_id << finalize);
		db["CAMERA_SHARES"].delete_many(document{} << "OwnerIndex" << INDEX << "MachineId" << machine_id << finalize);

		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception DeleteCamera: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception DeleteCamera\n");
		return -1;
	}
}

int MongoDB::RenameCamera(int64_t INDEX, const std::string& machine_id, const std::string& new_name)
{
	if (INDEX < 0 || machine_id.empty() || new_name.empty())
		return -1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["CAMERA"];

		auto filter = document{} << "INDEX" << INDEX << "MachineId" << machine_id << finalize;
		auto updateDoc = document{}
			<< "$set" << open_document
				<< "MachineName" << new_name
			<< close_document
			<< finalize;

		auto res = collection.update_one(filter.view(), updateDoc.view());
		if (!res || res->matched_count() == 0)
			return 1;
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception RenameCamera: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception RenameCamera\n");
		return -1;
	}
}

int MongoDB::ShareCamera(int64_t ownerIndex, const std::string& ownerEmail, const std::string& machineId, const std::string& guestEmail, bool canControl)
{
	const std::string guest = NormalizeEmail(guestEmail);
	const std::string owner = NormalizeEmail(ownerEmail);
	if (ownerIndex < 0 || machineId.empty() || guest.empty() || guest.find('@') == std::string::npos || guest == owner)
		return -1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];

		auto camDoc = db["CAMERA"].find_one(document{} << "INDEX" << ownerIndex << "MachineId" << machineId << finalize);
		if (!camDoc)
			return 1;

		auto shares = db["CAMERA_SHARES"];
		auto existing = shares.find_one(document{}
			<< "OwnerIndex" << ownerIndex
			<< "MachineId" << machineId
			<< "GuestEmail" << guest
			<< finalize);

		if (!existing)
		{
			const int64_t currentCount = shares.count_documents(document{}
				<< "OwnerIndex" << ownerIndex
				<< "MachineId" << machineId
				<< finalize);
			if (currentCount >= 10)
				return 2;
		}

		mongocxx::options::update opts;
		opts.upsert(true);
		const int64_t nowMs = CurrentEpochMs();

		auto filter = document{}
			<< "OwnerIndex" << ownerIndex
			<< "MachineId" << machineId
			<< "GuestEmail" << guest
			<< finalize;
		auto updateDoc = document{}
			<< "$set" << open_document
				<< "OwnerIndex" << ownerIndex
				<< "OwnerEmail" << owner
				<< "MachineId" << machineId
				<< "GuestEmail" << guest
				<< "CanControl" << canControl
				<< "UpdatedAtMs" << nowMs
			<< close_document
			<< "$setOnInsert" << open_document
				<< "CreatedAtMs" << nowMs
			<< close_document
			<< finalize;

		shares.update_one(filter.view(), updateDoc.view(), opts);
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception ShareCamera: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception ShareCamera\n");
		return -1;
	}
}

int MongoDB::UnshareCamera(int64_t requesterIndex, const std::string& requesterEmail, const std::string& machineId, const std::string& guestEmail)
{
	if (requesterIndex < 0 || machineId.empty())
		return -1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto shares = db["CAMERA_SHARES"];

		const std::string guest = NormalizeEmail(guestEmail);
		if (!guest.empty())
		{
			shares.delete_many(document{}
				<< "OwnerIndex" << requesterIndex
				<< "MachineId" << machineId
				<< "GuestEmail" << guest
				<< finalize);
		}
		else
		{
			const std::string me = NormalizeEmail(requesterEmail);
			if (me.empty())
				return -1;
			shares.delete_many(document{}
				<< "MachineId" << machineId
				<< "GuestEmail" << me
				<< finalize);
		}
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception UnshareCamera: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception UnshareCamera\n");
		return -1;
	}
}

std::vector<MongoDB::CameraShareRecord> MongoDB::GetCameraShares(int64_t ownerIndex, const std::string& machineId)
{
	std::vector<CameraShareRecord> list;
	if (ownerIndex < 0 || machineId.empty())
		return list;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto cursor = db["CAMERA_SHARES"].find(document{}
			<< "OwnerIndex" << ownerIndex
			<< "MachineId" << machineId
			<< finalize);

		for (auto doc : cursor)
		{
			CameraShareRecord rec;
			rec.ownerIndex = ownerIndex;
			rec.machineId = machineId;
			if (doc["OwnerEmail"] && doc["OwnerEmail"].type() == bsoncxx::type::k_utf8)
				rec.ownerEmail = std::string(doc["OwnerEmail"].get_utf8().value);
			if (doc["GuestEmail"] && doc["GuestEmail"].type() == bsoncxx::type::k_utf8)
				rec.guestEmail = std::string(doc["GuestEmail"].get_utf8().value);
			if (doc["CanControl"] && doc["CanControl"].type() == bsoncxx::type::k_bool)
				rec.canControl = doc["CanControl"].get_bool().value;
			if (doc["CreatedAtMs"] && doc["CreatedAtMs"].type() == bsoncxx::type::k_int64)
				rec.createdAtMs = doc["CreatedAtMs"].get_int64().value;
			list.push_back(std::move(rec));
		}
	}
	catch (const std::exception& e)
	{
		printf("exception GetCameraShares: %s\n", e.what());
	}
	catch (...)
	{
		printf("exception GetCameraShares\n");
	}
	return list;
}

std::vector<MongoDB::CameraShareRecord> MongoDB::GetSharedCamerasForGuest(const std::string& guestEmail)
{
	std::vector<CameraShareRecord> list;
	const std::string guest = NormalizeEmail(guestEmail);
	if (guest.empty())
		return list;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto camCol = db["CAMERA"];
		auto cursor = db["CAMERA_SHARES"].find(document{} << "GuestEmail" << guest << finalize);

		for (auto doc : cursor)
		{
			if (!doc["OwnerIndex"] || doc["OwnerIndex"].type() != bsoncxx::type::k_int64)
				continue;
			if (!doc["MachineId"] || doc["MachineId"].type() != bsoncxx::type::k_utf8)
				continue;

			CameraShareRecord rec;
			rec.ownerIndex = doc["OwnerIndex"].get_int64().value;
			rec.machineId = std::string(doc["MachineId"].get_utf8().value);
			rec.guestEmail = guest;
			if (doc["OwnerEmail"] && doc["OwnerEmail"].type() == bsoncxx::type::k_utf8)
				rec.ownerEmail = std::string(doc["OwnerEmail"].get_utf8().value);
			if (doc["CanControl"] && doc["CanControl"].type() == bsoncxx::type::k_bool)
				rec.canControl = doc["CanControl"].get_bool().value;
			if (doc["CreatedAtMs"] && doc["CreatedAtMs"].type() == bsoncxx::type::k_int64)
				rec.createdAtMs = doc["CreatedAtMs"].get_int64().value;

			auto camDoc = camCol.find_one(document{} << "INDEX" << rec.ownerIndex << "MachineId" << rec.machineId << finalize);
			if (!camDoc)
				continue;
			auto view = camDoc->view();
			if (view["MachineName"] && view["MachineName"].type() == bsoncxx::type::k_utf8)
				rec.machineName = std::string(view["MachineName"].get_utf8().value);
			else
				rec.machineName = rec.machineId;

			list.push_back(std::move(rec));
		}
	}
	catch (const std::exception& e)
	{
		printf("exception GetSharedCamerasForGuest: %s\n", e.what());
	}
	catch (...)
	{
		printf("exception GetSharedCamerasForGuest\n");
	}
	return list;
}

bool MongoDB::CheckCameraAccess(int64_t viewerIndex, const std::string& viewerEmail, int64_t cameraOwnerIndex, const std::string& machineId, bool& outCanControl)
{
	outCanControl = false;
	if (viewerIndex >= 0 && viewerIndex == cameraOwnerIndex)
	{
		outCanControl = true;
		return true;
	}

	const std::string guest = NormalizeEmail(viewerEmail);
	if (guest.empty() || cameraOwnerIndex < 0 || machineId.empty())
		return false;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto doc = db["CAMERA_SHARES"].find_one(document{}
			<< "OwnerIndex" << cameraOwnerIndex
			<< "MachineId" << machineId
			<< "GuestEmail" << guest
			<< finalize);
		if (!doc)
			return false;
		auto view = doc->view();
		if (view["CanControl"] && view["CanControl"].type() == bsoncxx::type::k_bool)
			outCanControl = view["CanControl"].get_bool().value;
		return true;
	}
	catch (...)
	{
		return false;
	}
}

std::vector<std::string> MongoDB::GetSharedGuestEmails(int64_t ownerIndex, const std::string& machineId)
{
	std::vector<std::string> emails;
	if (ownerIndex < 0 || machineId.empty())
		return emails;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto cursor = db["CAMERA_SHARES"].find(document{}
			<< "OwnerIndex" << ownerIndex
			<< "MachineId" << machineId
			<< finalize);
		for (auto doc : cursor)
		{
			if (doc["GuestEmail"] && doc["GuestEmail"].type() == bsoncxx::type::k_utf8)
				emails.push_back(std::string(doc["GuestEmail"].get_utf8().value));
		}
	}
	catch (...)
	{
	}
	return emails;
}

int MongoDB::UpsertSubscription(const SubscriptionRecord& rec)
{
	if (rec.index < 0 || rec.purchaseToken.empty() || rec.productId.empty())
		return -1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["SUBSCRIPTIONS"];

		auto existing = collection.find_one(document{} << "PurchaseToken" << rec.purchaseToken << finalize);
		if (existing)
		{
			auto view = existing->view();
			if (view["INDEX"] && view["INDEX"].type() == bsoncxx::type::k_int64)
			{
				const int64_t ownerIndex = view["INDEX"].get_int64().value;
				if (ownerIndex != rec.index)
				{
					printf("UpsertSubscription token already bound to another account (%lld != %lld)\n",
						static_cast<long long>(ownerIndex), static_cast<long long>(rec.index));
					return -2;
				}
			}
		}

		const int64_t nowMs = rec.updatedAtMs > 0 ? rec.updatedAtMs : CurrentEpochMs();
		mongocxx::options::update opts;
		opts.upsert(true);

		auto filter = document{} << "PurchaseToken" << rec.purchaseToken << finalize;
		auto updateDoc = document{}
			<< "$set" << open_document
				<< "INDEX" << rec.index
				<< "PackageName" << rec.packageName
				<< "ProductId" << rec.productId
				<< "PurchaseToken" << rec.purchaseToken
				<< "OrderId" << rec.orderId
				<< "SubscriptionState" << rec.subscriptionState
				<< "ExpiryTimeMs" << rec.expiryTimeMs
				<< "AutoRenewing" << rec.autoRenewing
				<< "Acknowledged" << rec.acknowledged
				<< "UpdatedAtMs" << nowMs
				<< "UpdatedAt" << bsoncxx::types::b_date(std::chrono::system_clock::now())
			<< close_document
			<< finalize;

		collection.update_one(filter.view(), updateDoc.view(), opts);
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception UpsertSubscription: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception UpsertSubscription\n");
		return -1;
	}
}

int MongoDB::UpdateSubscriptionByToken(
	const std::string& purchaseToken,
	const std::string& subscriptionState,
	int64_t expiryTimeMs,
	bool autoRenewing,
	bool acknowledged,
	const std::string& orderId,
	int64_t& outIndex)
{
	outIndex = -1;
	if (purchaseToken.empty())
		return -1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["SUBSCRIPTIONS"];

		auto existing = collection.find_one(document{} << "PurchaseToken" << purchaseToken << finalize);
		if (!existing)
			return 1;

		auto view = existing->view();
		if (view["INDEX"] && view["INDEX"].type() == bsoncxx::type::k_int64)
			outIndex = view["INDEX"].get_int64().value;

		const int64_t nowMs = CurrentEpochMs();
		auto filter = document{} << "PurchaseToken" << purchaseToken << finalize;
		auto setBuilder = document{};
		auto inner = setBuilder << "$set" << open_document
			<< "SubscriptionState" << subscriptionState
			<< "ExpiryTimeMs" << expiryTimeMs
			<< "AutoRenewing" << autoRenewing
			<< "Acknowledged" << acknowledged
			<< "UpdatedAtMs" << nowMs
			<< "UpdatedAt" << bsoncxx::types::b_date(std::chrono::system_clock::now());
		if (!orderId.empty())
			inner << "OrderId" << orderId;
		auto updateDoc = inner << close_document << finalize;

		collection.update_one(filter.view(), updateDoc.view());
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception UpdateSubscriptionByToken: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception UpdateSubscriptionByToken\n");
		return -1;
	}
}

std::vector<MongoDB::SubscriptionRecord> MongoDB::GetSubscriptionsForUser(int64_t index)
{
	std::vector<SubscriptionRecord> records;
	if (index < 0)
		return records;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["SUBSCRIPTIONS"];

		auto cursor = collection.find(document{} << "INDEX" << index << finalize);
		for (auto doc : cursor)
		{
			SubscriptionRecord rec;
			rec.index = index;
			if (doc["PackageName"] && doc["PackageName"].type() == bsoncxx::type::k_utf8)
				rec.packageName = std::string(doc["PackageName"].get_utf8().value);
			if (doc["ProductId"] && doc["ProductId"].type() == bsoncxx::type::k_utf8)
				rec.productId = std::string(doc["ProductId"].get_utf8().value);
			if (doc["PurchaseToken"] && doc["PurchaseToken"].type() == bsoncxx::type::k_utf8)
				rec.purchaseToken = std::string(doc["PurchaseToken"].get_utf8().value);
			if (doc["OrderId"] && doc["OrderId"].type() == bsoncxx::type::k_utf8)
				rec.orderId = std::string(doc["OrderId"].get_utf8().value);
			if (doc["SubscriptionState"] && doc["SubscriptionState"].type() == bsoncxx::type::k_utf8)
				rec.subscriptionState = std::string(doc["SubscriptionState"].get_utf8().value);
			if (doc["ExpiryTimeMs"] && doc["ExpiryTimeMs"].type() == bsoncxx::type::k_int64)
				rec.expiryTimeMs = doc["ExpiryTimeMs"].get_int64().value;
			if (doc["AutoRenewing"] && doc["AutoRenewing"].type() == bsoncxx::type::k_bool)
				rec.autoRenewing = doc["AutoRenewing"].get_bool().value;
			if (doc["Acknowledged"] && doc["Acknowledged"].type() == bsoncxx::type::k_bool)
				rec.acknowledged = doc["Acknowledged"].get_bool().value;
			if (doc["UpdatedAtMs"] && doc["UpdatedAtMs"].type() == bsoncxx::type::k_int64)
				rec.updatedAtMs = doc["UpdatedAtMs"].get_int64().value;
			records.push_back(std::move(rec));
		}
	}
	catch (const std::exception& e)
	{
		printf("exception GetSubscriptionsForUser: %s\n", e.what());
	}
	catch (...)
	{
		printf("exception GetSubscriptionsForUser\n");
	}
	return records;
}

bool MongoDB::UpdateViewingQuota(int64_t index, int seconds, const std::string& rewardId, ViewingQuota& result)
{
	constexpr int dailySeconds = 5 * 60;
	constexpr int rewardSeconds = 600;
	const auto koreanTime = std::chrono::system_clock::to_time_t(
		std::chrono::system_clock::now() + std::chrono::hours(9));
	std::tm date{};
	if (gmtime_s(&date, &koreanTime) != 0)
		return false;
	char day[11]{};
	if (std::strftime(day, sizeof(day), "%Y-%m-%d", &date) == 0)
		return false;

	try
	{
		auto client = GetPool().acquire();
		auto collection = (*client)[default_db_name]["VIEWING_QUOTA"];
		auto account = make_document(kvp("_id", index));
		const std::string dayField = std::string("Days.") + day;
		const std::string rewardField = "Rewards." + rewardId;
		for (int attempt = 0; attempt < 8; ++attempt)
		{
			auto record = collection.find_one(account.view());
			if (!record)
			{
				mongocxx::options::update options;
				options.upsert(true);
				try
				{
					auto initial = make_document(kvp("$setOnInsert", make_document(
						kvp("INDEX", index), kvp("Revision", int64_t{0}), kvp("BonusSeconds", 0), kvp("BonusDay", std::string(day)), kvp(dayField, 0))));
					collection.update_one(account.view(), initial.view(), options);
				}
				catch (const std::exception&)
				{
					if (!collection.find_one(account.view()))
						throw;
				}
				continue;
			}

			auto view = record->view();
			int watched = 0;
			bool hasToday = false;
			if (auto days = view["Days"])
			{
				if (auto usage = days.get_document().view()[day])
				{
					watched = usage.get_int32().value;
					hasToday = true;
				}
			}
			const auto storedBonus = view["BonusSeconds"];
			const auto storedBonusDay = view["BonusDay"];
			const auto rewards = view["Rewards"];
			const auto isToday = [&day](const auto& field)
			{
				if (!field || field.type() != bsoncxx::type::k_utf8)
					return false;
				const auto value = field.get_utf8().value;
				return std::string(value.data(), value.size()) == day;
			};
			const bool bonusDayNeedsUpdate = !isToday(storedBonusDay);
			int bonus = storedBonus ? storedBonus.get_int32().value : 0;
			if (bonusDayNeedsUpdate)
			{
				// Preserve a legacy balance only when its reward was earned today.
				bool earnedToday = false;
				if (!storedBonusDay && bonus > 0 && rewards)
				{
					for (const auto& reward : rewards.get_document().view())
					{
						if (isToday(reward))
						{
							earnedToday = true;
							break;
						}
					}
				}
				if (!earnedToday)
					bonus = 0;
			}
			const int freeLeft = watched < dailySeconds ? dailySeconds - watched : 0;
			bool granted = false;
			bool grantNew = false;
			if (!rewardId.empty())
			{
				const auto previousReward = rewards ? rewards.get_document().view()[rewardId] : bsoncxx::document::element{};
				granted = isToday(previousReward);
				grantNew = !previousReward && freeLeft == 0 && bonus == 0;
				if (grantNew)
					bonus += rewardSeconds;
			}
			const int used = seconds < freeLeft + bonus ? seconds : freeLeft + bonus;
			watched += used;
			if (used > freeLeft)
				bonus -= used - freeLeft;

			const auto storedRevision = view["Revision"];
			if (used > 0 || grantNew || !hasToday || !storedBonus || !storedRevision || bonusDayNeedsUpdate)
			{
				const auto revision = storedRevision ? storedRevision.get_int64().value : int64_t{0};
				auto filter = storedRevision
					? make_document(kvp("_id", index), kvp("Revision", revision))
					: make_document(kvp("_id", index), kvp("Revision", make_document(kvp("$exists", false))));
				bsoncxx::builder::basic::document updates;
				updates.append(kvp(dayField, watched), kvp("BonusSeconds", bonus),
					kvp("BonusDay", std::string(day)), kvp("Revision", revision + 1));
				if (grantNew)
					updates.append(kvp(rewardField, std::string(day)));
				auto update = make_document(kvp("$set", updates.view()));
				auto changed = collection.update_one(filter.view(), update.view());
				if (!changed || changed->matched_count() == 0)
					continue;
			}
			result.remainingSeconds = (watched < dailySeconds ? dailySeconds - watched : 0) + bonus;
			result.bonusSeconds = bonus;
			result.rewardGranted = granted || grantNew;
			return true;
		}
	}
	catch (const std::exception& e)
	{
		printf("UpdateViewingQuota: %s\n", e.what());
	}
	return false;
}

std::list<string> MongoDB::GetPurchaseList(int64_t INDEX)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		std::list<string> list;
		std::set<std::string> seen;
		std::set<std::string> managedProducts;
		const int64_t nowMs = CurrentEpochMs();

		// 1. 정식 구독 컬렉션(SUBSCRIPTIONS): 만료 전 + 활성/유예/취소유예 상태만 인정
		auto subCollection = db["SUBSCRIPTIONS"];
		auto subCursor = subCollection.find(document{} << "INDEX" << INDEX << finalize);
		for (auto doc : subCursor)
		{
			if (!doc["ProductId"] || doc["ProductId"].type() != bsoncxx::type::k_utf8)
				continue;
			std::string productId(doc["ProductId"].get_utf8().value);
			managedProducts.insert(productId);

			std::string state;
			int64_t expiryMs = 0;
			if (doc["SubscriptionState"] && doc["SubscriptionState"].type() == bsoncxx::type::k_utf8)
				state = std::string(doc["SubscriptionState"].get_utf8().value);
			if (doc["ExpiryTimeMs"] && doc["ExpiryTimeMs"].type() == bsoncxx::type::k_int64)
				expiryMs = doc["ExpiryTimeMs"].get_int64().value;

			if (IsSubscriptionEntitled(state, expiryMs, nowMs) && seen.insert(productId).second)
				list.push_back(std::move(productId));
		}

		// 2. 레거시 영구 구매(PURCHASE) 하위 호환 (SUBSCRIPTIONS 에서 관리하지 않는 상품만)
		auto collection = db["PURCHASE"];
		auto order = bsoncxx::builder::stream::document{} << "reg-time" << -1 << bsoncxx::builder::stream::finalize;
		auto opts = mongocxx::options::find{};
		opts.sort(order.view());
		opts.limit(100);

		auto cursor = collection.find({ document{} << "INDEX" << INDEX << finalize }, opts);
		for (auto doc : cursor)
		{
			if (!doc["PurchaseId"] || doc["PurchaseId"].type() != bsoncxx::type::k_utf8)
				continue;
			std::string productId(doc["PurchaseId"].get_utf8().value);
			if (managedProducts.count(productId) == 0 && seen.insert(productId).second)
				list.push_back(std::move(productId));
		}

		return list;
	}
	catch (const std::exception& e)
	{
		printf("exception GetPurchaseList: %s\n", e.what());
		return std::list<string>();
	}
	catch (...)
	{
		printf("exception GetPurchaseList\n");
		return std::list<string>();
	}
}

int MongoDB::InsertPurchase(int64_t INDEX, const std::string& purchase_id)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection collection = db["PURCHASE"];
		bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
			collection.find_one(document{} << "INDEX" << INDEX << "PurchaseId" << purchase_id << finalize);
		if (maybe_result) // 이미 존재한다.
		{
			return 0;
		}
		else
		{
			///////////////////////////////////////////////////////////
			///////insert 
			{
				auto builder = bsoncxx::builder::stream::document{};
				bsoncxx::document::value doc_value = builder
					<< "INDEX" << INDEX
					<< "PurchaseId" << purchase_id
					<< "RegTime" << bsoncxx::types::b_date(std::chrono::system_clock::now())
					<< bsoncxx::builder::stream::finalize;

				bsoncxx::document::view view = doc_value.view();

				bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
					collection.insert_one(view);

				// 생성 실패
				if (!result)
				{
					printf("fail insert Purchase Index %I64d query failed \n", INDEX);

					return -1;
				}

			}
		}
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception InsertPurchase: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception InsertPurchase\n");
		return -1;
	}
}

int MongoDB::RegisterCamera(int64_t INDEX, const std::string& machine_id, const std::string& machine_name, int max_cameras)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection collection = db["CAMERA"];
		bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
			collection.find_one(document{} << "INDEX" << INDEX << "MachineId" << machine_id <<finalize);
		if (maybe_result) //카메라가 이미 존재한다.
		{
			return 0;
		}
		else
		{
			if (max_cameras > 0)
			{
				const auto current_count = collection.count_documents(document{} << "INDEX" << INDEX << finalize);
				if (current_count >= static_cast<std::int64_t>(max_cameras))
					return 2;
			}

			///////////////////////////////////////////////////////////
			///////insert 
			{
				auto builder = bsoncxx::builder::stream::document{};
				bsoncxx::document::value doc_value = builder
					<< "INDEX" << INDEX
					<< "MachineId" << machine_id
					<< "MachineName" << machine_name
					<< "RegTime" << bsoncxx::types::b_date(std::chrono::system_clock::now())
					<< bsoncxx::builder::stream::finalize;

				bsoncxx::document::view view = doc_value.view();

				bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
					collection.insert_one(view);

				//카메라 생성 실패
				if (!result)
				{
					printf("fail insert Index %I64d query failed \n", INDEX);

					return -1;
				}

			}
		}
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception RegisterCamera: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception RegisterCamera\n");
		return -1;
	}
}

int MongoDB::UpdaetQNS(int64_t Index, const std::string& contents)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection collection = db["QNS"];
		///////////////////////////////////////////////////////////
		/////insert 
		auto builder = bsoncxx::builder::stream::document{};
		bsoncxx::document::value doc_value = builder
			<< "INDEX" << Index
			<< "contents" << contents
			<< "reg-time" << bsoncxx::types::b_date(std::chrono::system_clock::now())
			<< bsoncxx::builder::stream::finalize;

		bsoncxx::document::view view = doc_value.view();

		bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
			collection.insert_one(view);

		if (!result)
		{
			printf("UpdaetQNS  Index %I64d query failed \n", Index);

			return -1;
		}

		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception UpdaetQNS: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception UpdaetQNS\n");
		return -1;
	}
}

std::list<tuple<string, string, string>> MongoDB::PrayList(int count)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		std::list<tuple<string, string, string>> prayList;
		auto collection = db["PRAY"];

		auto order = bsoncxx::builder::stream::document{} << "reg-time" << -1 << bsoncxx::builder::stream::finalize;

		auto opts = mongocxx::options::find{};
		opts.sort(order.view());
		opts.limit(count);

		auto cursor = collection.find({}, opts);

		int irank = 1;

		for (auto doc : cursor)
		{
			auto name = doc["name"].get_utf8().value;
			auto content = doc["contents"].get_utf8().value;

			auto time_reg = doc["reg-time"].get_date().value;

			auto time = doc["time"].get_utf8().value;

			//tm local_tm;
			//localtime_s(&local_tm ,&timestamp);

			//char buff[256];
			//sprintf_s(buff,256, "%d-%d-%d %02d:%02d:%02d", local_tm.tm_year + 1900, local_tm.tm_mon + 1, local_tm.tm_mday, local_tm.tm_hour, local_tm.tm_min, local_tm.tm_sec);

			prayList.push_back(tuple<string, string, string>(name, content, time));
		}

		return prayList;
	}
	catch (const std::exception& e)
	{
		printf("exception PrayList: %s\n", e.what());
		return std::list<tuple<string, string, string>>();
	}
	catch (...)
	{
		printf("exception PrayList\n");
		return std::list<tuple<string, string, string>>();
	}

}


int MongoDB::UpdaetPray(const std::string& name, const std::string& contents)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		std::time_t t = std::time(0);   // get time now
		std::tm now;

		localtime_s(&now, &t);

		string time;

		time.append(to_string((now.tm_year + 1900)));
		time.append("-");
		time.append(to_string((now.tm_mon + 1)));
		time.append("-");
		time.append(to_string((now.tm_mday)));
		time.append("-");
		time.append(to_string((now.tm_hour)));
		time.append("-");
		time.append(to_string((now.tm_min)));


		mongocxx::collection collection = db["PRAY"];
		///////////////////////////////////////////////////////////
		/////insert 
		auto builder = bsoncxx::builder::stream::document{};
		bsoncxx::document::value doc_value = builder
			<< "name" << name
			<< "contents" << contents
			<< "reg-time" << bsoncxx::types::b_date(std::chrono::system_clock::now())
			<< "time" << time
			<< bsoncxx::builder::stream::finalize;

		bsoncxx::document::view view = doc_value.view();

		bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
			collection.insert_one(view);

		if (!result)
		{
			printf("UpdaetPray name %s query failed \n", name.c_str());

			return -1;
		}

		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception UpdaetPray: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception UpdaetPray\n");
		return -1;
	}
}


int	 MongoDB::ProcedureUserLogout(const int64_t id)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection collection = db["CONCURRENTUSER"];

		collection.delete_many(document{} << "INDEX" << id << finalize);
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception ProcedureUserLogout: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception ProcedureUserLogout\n");
		return -1;
	}
}

int  MongoDB::DeleteAllConcurrentUser()
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection collection = db["CONCURRENTUSER"];
		collection.delete_many(document{} << finalize);

		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception DeleteAllConcurrentUser: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception DeleteAllConcurrentUser\n");
		return -1;
	}
}


static int64_t NextIndex(mongocxx::database& db)
{
	try
	{

		auto collection = db["INDEX"];

		bsoncxx::builder::stream::document query{};
		bsoncxx::builder::stream::document update{};
		update << "$inc" << bsoncxx::builder::stream::open_document <<
			"INDEX" << 1 <<
			bsoncxx::builder::stream::close_document;

		auto serverQuery = collection.find_one_and_update(query.view(), update.view());

		if (serverQuery) {
			//Do something

			int64_t index = serverQuery.get().view()["INDEX"].get_int64();
			return index;
		}
		else
		{
			static std::mutex initializationLock;
			std::lock_guard<std::mutex> lock(initializationLock);
			serverQuery = collection.find_one_and_update(query.view(), update.view());
			if (serverQuery)
				return serverQuery->view()["INDEX"].get_int64();

			auto builder = bsoncxx::builder::stream::document{};
			bsoncxx::document::value doc_value = builder
				<< "INDEX" << bsoncxx::types::b_int64()
				<< bsoncxx::builder::stream::finalize;

			bsoncxx::document::view view = doc_value.view();

			bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
				collection.insert_one(view);
		}

		serverQuery = collection.find_one_and_update(query.view(), update.view());
		if (serverQuery) {
			//Do something

			int64_t index = serverQuery.get().view()["INDEX"].get_int64();
			return index;
		}

		return -1;
	}
	catch (...)
	{
		printf("exception GetNextIndex \n");
		return -1;
	}
}

int64_t MongoDB::GetNextIndex()
{
	try
	{
		auto client = GetPool().acquire();
		auto db = (*client)[default_db_name];
		return NextIndex(db);
	}
	catch (...)
	{
		printf("exception acquiring a client for GetNextIndex\n");
		return -1;
	}
}

int		MongoDB::ProcedureUserLogin(const std::string& google_uid, const std::string& pwd, std::string& szKey, int& Score, INT64& Index, int& Level)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection collection = db["ACCOUNT"];
		bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
			collection.find_one(document{} << "GoogleUId" << google_uid << finalize);
		if (maybe_result) //캐릭터가 이미 존재한다.
		{
			auto passwd = maybe_result->view()["Pwd"];
			if (passwd.get_utf8().value.data() != pwd)
			{
				printf("invalid passwd %s\n", google_uid.c_str());
				return -1;
			}

			auto viewScore = maybe_result->view()["Score"];
			Score = viewScore.get_int32().value;

			auto viewLevel = maybe_result->view()["Level"];
			Level = viewLevel.get_int32().value;

			auto viewIndex = maybe_result->view()["INDEX"];
			Index = viewIndex.get_int64().value;
		}
		else
		{
			///////////////////////////////////////////////////////////
			///////insert 
			{
				int64_t index = NextIndex(db);
				if (index < 0)
					return -1;

				auto builder = bsoncxx::builder::stream::document{};
				bsoncxx::document::value doc_value = builder
					<< "GoogleUId" << google_uid
					<< "Pwd" << pwd
					<< "LastLoginTime" << bsoncxx::types::b_date(std::chrono::system_clock::now())
					<< "Score" << 0
					<< "Level" << 0
					<< "INDEX" << index
					<< bsoncxx::builder::stream::finalize;

				bsoncxx::document::view view = doc_value.view();

				bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
					collection.insert_one(view);

				//캐릭터 생성 실패
				if (!result)
				{
					printf("fail insert ACCOUNT  Index %I64d query failed \n", Index);

					return -1;
				}

				//concurrent
				{
					UUID id1;
					UuidCreate(&id1);
					char* tmp = nullptr;
					if (UuidToStringA(&id1, (RPC_CSTR*)&tmp) == RPC_S_OK && tmp != nullptr)
					{
						szKey = tmp;
						RpcStringFreeA((RPC_CSTR*)&tmp);
					}

					mongocxx::collection collection2 = db["CONCURRENTUSER"];

					auto builder2 = bsoncxx::builder::stream::document{};
					bsoncxx::document::value doc_value2 = builder2
						<< "Type" << 2
						<< "SessionKey" << szKey
						<< "INDEX" << index
						<< bsoncxx::builder::stream::finalize;

					bsoncxx::document::view view2 = doc_value2.view();

					bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
						collection2.insert_one(view2);

					if (!result)
					{
						printf("fail insert CONCURRENTUSER  Index %I64d query failed \n", Index);
						return -1;
					}
				}

				//auto index_specification = document{} << "INDEX" << 1 << finalize;
				//collection.create_index(std::move(index_specification));
				Index = index;
			}
		}
		return 0;
	}
	catch (...)
	{
		printf("exception ProcedureUserLogin \n");
		return -1;
	}
}


int MongoDB::CreateRoom(const std::string& room_name, INT64 user_id, const std::string& user_name, int channel)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection room_collection = db["ROOMS"];

		mongocxx::collection user_collection = db["ROOM_USERS"];

		int64_t rooom_index = NextIndex(db);
		if (rooom_index < 0)
			return -1;

		auto builder = bsoncxx::builder::stream::document{};
		bsoncxx::document::value doc_value = builder
			<< "RoomId" << rooom_index
			<< "Pwd" << ""
			<< "LastLoginTime" << bsoncxx::types::b_date(std::chrono::system_clock::now())
			<< "Name" << room_name
			<< "Channel" << channel
			<< bsoncxx::builder::stream::finalize;

		bsoncxx::document::view view = doc_value.view();

		bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
			room_collection.insert_one(view);

		//방 생성 실패
		if (!result)
		{
			printf("fail insert ACCOUNT  Index %I64d query failed \n", user_id);

			return -1;
		}

		///////////////////////////////////////////////////////////
		///////user insert 
		{
			auto builder = bsoncxx::builder::stream::document{};
			bsoncxx::document::value doc_value = builder
				<< "UserId" << user_id
				<< "Name" << user_name
				<< "RoomId" << rooom_index
				<< bsoncxx::builder::stream::finalize;

			bsoncxx::document::view view = doc_value.view();

			bsoncxx::stdx::optional<mongocxx::result::insert_one> result = user_collection.insert_one(view);

			//유저 생성 실패
			if (!result)
			{
				printf("fail insert ACCOUNT  Index %I64d query failed \n", user_id);

				return -1;
			}
		}

		return static_cast<int>(rooom_index);
	}
	catch (const std::exception& e)
	{
		printf("exception CreateRoom: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception CreateRoom\n");
		return -1;
	}
}

namespace
{
	std::mutex& RoomMembershipLock(int roomId)
	{
		static std::array<std::mutex, 64> locks;
		return locks[static_cast<unsigned int>(roomId) % locks.size()];
	}
}

int MongoDB::EnterRoom(int room_id, INT64 user_id, const std::string& user_name)
{
	std::lock_guard<std::mutex> lock(RoomMembershipLock(room_id));
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection room_collection = db["ROOMS"];
		bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
			room_collection.find_one(document{} << "RoomId" << room_id << finalize);
		if (!maybe_result) //방이 없다.
		{
			return -1;
		}
		else
		{
			mongocxx::collection user_collection = db["ROOM_USERS"];
			bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
				user_collection.find_one(document{} << "UserId" << user_id << finalize);
			if (maybe_result) //이미 유저가 있다.
			{
				return 0;
			}

			///////////////////////////////////////////////////////////
			///////insert 
			{

				auto builder = bsoncxx::builder::stream::document{};
				bsoncxx::document::value doc_value = builder
					<< "UserId" << user_id
					<< "Name" << user_name
					<< "RoomId" << room_id
					<< bsoncxx::builder::stream::finalize;

				bsoncxx::document::view view = doc_value.view();

				bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
					user_collection.insert_one(view);

				//유저 생성 실패
				if (!result)
				{
					printf("fail insert ACCOUNT  Index %I64d query failed \n", user_id);

					return -1;
				}
			}
		}
		return 0;
	}
	catch (...)
	{
		printf("exception EnterRoom\n");
		return -1;
	}
}

int MongoDB::LeaveRoom(int room_id, INT64 user_id, const std::string& user_name)
{
	std::lock_guard<std::mutex> lock(RoomMembershipLock(room_id));
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection room_collection = db["ROOMS"];
		bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
			room_collection.find_one(document{} << "RoomId" << room_id << finalize);
		if (!maybe_result) //방이 없다.
		{
			return -1;
		}
		else
		{
			{
				mongocxx::collection user_collection = db["ROOM_USERS"];
				user_collection.delete_many(document{} << "RoomId" << room_id << "UserId" << user_id << finalize);
			}

			{
				mongocxx::collection user_collection = db["ROOM_USERS"];
				bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result =
					user_collection.find_one(document{} << "RoomId" << room_id << finalize);
				if (!maybe_result) //방에 더이상 유저가 없다.
				{
					mongocxx::collection user_collection = db["ROOMS"];
					user_collection.delete_many(document{} << "RoomId" << room_id << finalize);
					return 1;
				}
			}
		}
		return 0;
	}
	catch (...)
	{
		printf("exception LeaveRoom\n");
		return -1;
	}
}

int MongoDB::AddRoomMessage(int room_id, INT64 user_id, const std::string& user_name,
	const std::string& msg, const std::string& time, const std::vector<std::string>& photos,
	const std::string& videoId, const std::string& video)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		mongocxx::collection room_collection = db["ROOM_MSG"];

		auto binary = [](const std::string& bytes)
		{
			return bsoncxx::types::b_binary{ bsoncxx::binary_sub_type::k_binary,
				static_cast<uint32_t>(bytes.size()), reinterpret_cast<const uint8_t*>(bytes.data()) };
		};

		bsoncxx::builder::basic::document builder;
		builder.append(kvp("UserId", user_id), kvp("Name", user_name), kvp("RoomId", room_id),
			kvp("Time", time), kvp("Msg", msg));
		if (!photos.empty())
		{
			bsoncxx::builder::basic::array array;
			for (const auto& photo : photos)
				array.append(binary(photo));
			builder.append(kvp("Photos", array.view()));
		}
		if (!video.empty())
			builder.append(kvp("VideoId", videoId), kvp("Video", binary(video)));
		auto doc_value = builder.extract();

		bsoncxx::document::view view = doc_value.view();

		bsoncxx::stdx::optional<mongocxx::result::insert_one> result =
			room_collection.insert_one(view);

		if (!result)
			return -1;

		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception AddRoomMessage: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception AddRoomMessage\n");
		return -1;
	}
}


std::list<RoomChatRecord> MongoDB::LoadRoomMessage(int room_id, int count)
{
	std::list<RoomChatRecord> messages;
	try
	{
		auto client = GetPool().acquire();
		auto collection = (*client)[default_db_name]["ROOM_MSG"];
		auto order = make_document(kvp("_id", -1));
		auto projection = make_document(kvp("Video", 0));
		auto filter = make_document(kvp("RoomId", room_id));
		auto opts = mongocxx::options::find{};
		opts.sort(order.view());
		opts.limit(count);
		opts.projection(projection.view());

		for (auto doc : collection.find(filter.view(), opts))
		{
			RoomChatRecord record;
			record.name = doc["Name"].get_utf8().value.to_string();
			record.time = doc["Time"].get_utf8().value.to_string();
			record.text = doc["Msg"].get_utf8().value.to_string();
			auto videoId = doc["VideoId"];
			if (videoId && videoId.type() == bsoncxx::type::k_utf8)
				record.videoId = videoId.get_utf8().value.to_string();

			auto photos = doc["Photos"];
			if (photos && photos.type() == bsoncxx::type::k_array)
			{
				for (auto item : photos.get_array().value)
				{
					if (item.type() != bsoncxx::type::k_binary)
						continue;
					auto binary = item.get_binary();
					if (binary.size > 0 && binary.size <= 2 * 1024 * 1024 && record.photos.size() < 5)
						record.photos.emplace_back(reinterpret_cast<const char*>(binary.bytes), binary.size);
				}
			}
			messages.push_front(std::move(record));
		}
	}
	catch (const std::exception& e)
	{
		printf("exception LoadRoomMessage: %s\n", e.what());
	}
	return messages;
}

std::string MongoDB::LoadRoomVideo(int roomId, const std::string& videoId)
{
	try
	{
		auto client = GetPool().acquire();
		auto collection = (*client)[default_db_name]["ROOM_MSG"];
		auto filter = make_document(kvp("RoomId", roomId), kvp("VideoId", videoId));
		auto doc = collection.find_one(filter.view());
		if (doc)
		{
			auto value = doc->view()["Video"];
			if (value && value.type() == bsoncxx::type::k_binary)
			{
				auto binary = value.get_binary();
				if (binary.size <= 8 * 1024 * 1024)
					return std::string(reinterpret_cast<const char*>(binary.bytes), binary.size);
			}
		}
	}
	catch (const std::exception& e)
	{
		printf("exception LoadRoomVideo: %s\n", e.what());
	}
	return {};
}

/*std::set<int> LoadRooms(INT64 user_id,int count = 100)
{
	std::set<int> list;

	auto collection = db["ROOM"];


	auto opts = mongocxx::options::find{};
	opts.limit(count);

	auto cursor = collection.find(document{} << "UserId" << user_id << finalize);

	int irank = 1;

	for (auto doc : cursor)
	{
		auto userid = doc["UserId"].get_int64().value;
		auto room_id = doc["RoomId"].get_int32().value;


		list.insert(room_id);
	}

	return list;
}*/

std::list<tuple<int, string, string, int>> MongoDB::LoadRooms(int count)
{
	std::list<tuple<int, string, string, int>> list;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;

		auto db = client[default_db_name];

		auto collection = db["ROOMS"];

		auto cursor = collection.find({});

		for (auto doc : cursor)
		{
			auto name = doc["Name"].get_utf8().value;
			auto room_id = doc["RoomId"].get_int64().value;
			auto pwd = doc["Pwd"].get_utf8().value;

			// 채널 도입 전에 만든 방은 Channel 이 없다 (0)
			int channel = 0;
			if (doc["Channel"] && doc["Channel"].type() == bsoncxx::type::k_int32)
				channel = doc["Channel"].get_int32().value;

			list.push_back(tuple<int, string, string, int>(static_cast<int>(room_id), name, pwd, channel));
		}
	}
	catch (const std::exception& e)
	{
		printf("exception LoadRooms: %s\n", e.what());
	}
	catch (...)
	{
		printf("exception LoadRooms\n");
	}

	return list;
}

int MongoDB::UpsertDeviceSession(int64_t index, const std::string& machine_id, const std::string& token, const std::string& email, const std::string& name)
{
	if (index < 0 || machine_id.empty() || token.empty())
		return -1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["DEVICE_SESSIONS"];

		mongocxx::options::update opts;
		opts.upsert(true);

		auto filter = make_document(
			kvp("INDEX", index),
			kvp("MachineId", machine_id));

		auto update = make_document(
			kvp("$set", make_document(
				kvp("INDEX", index),
				kvp("MachineId", machine_id),
				kvp("Token", token),
				kvp("Email", email),
				kvp("Name", name),
				kvp("UpdatedAt", bsoncxx::types::b_date(std::chrono::system_clock::now())))));

		auto result = collection.update_one(filter.view(), update.view(), opts);
		if (!result)
			return -1;

		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception UpsertDeviceSession: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception UpsertDeviceSession\n");
		return -1;
	}
}

int MongoDB::ValidateDeviceSession(int64_t index, const std::string& machine_id, const std::string& token, std::string& out_email, std::string& out_name)
{
	if (index < 0 || machine_id.empty() || token.empty())
		return 1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["DEVICE_SESSIONS"];

		auto filter = make_document(
			kvp("INDEX", index),
			kvp("MachineId", machine_id),
			kvp("Token", token));

		bsoncxx::stdx::optional<bsoncxx::document::value> maybe_result = collection.find_one(filter.view());
		if (!maybe_result)
			return 1;

		auto view = maybe_result->view();
		if (view["Email"] && view["Email"].type() == bsoncxx::type::k_utf8)
		{
			auto sv = view["Email"].get_utf8().value;
			out_email.assign(sv.data(), sv.size());
		}
		if (view["Name"] && view["Name"].type() == bsoncxx::type::k_utf8)
		{
			auto sv = view["Name"].get_utf8().value;
			out_name.assign(sv.data(), sv.size());
		}

		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception ValidateDeviceSession: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception ValidateDeviceSession\n");
		return -1;
	}
}

int MongoDB::DeleteAccountData(int64_t index)
{
	if (index < 0)
		return -1;

	// 자녀 안심앱의 가족에서도 나간다. 마지막 부모면 가족 전체가 정리된다.
	if (SafeLeave(index) < 0)
		return -1;
	if (QuizDeleteUser(index) < 0)
		return -1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];

		auto filter = document{} << "INDEX" << index << finalize;
		const char* collections[] = {
			"CAMERA",
			"DEVICE_SESSIONS",
			"PUSH_TOKENS",
			"SAFE_PUSH_TOKENS",
			"CONCURRENTUSER",
			"SUBSCRIPTIONS",
			"VIEWING_QUOTA",
			"PURCHASE",
			"QNS",
			"ACCOUNT"
		};

		for (const char* name : collections)
		{
			db[name].delete_many(filter.view());
		}
		db["CAMERA_SHARES"].delete_many(document{} << "OwnerIndex" << index << finalize);

		printf("DeleteAccountData completed for index %lld\n", static_cast<long long>(index));
		return 0;
	}
	catch (const std::exception& e)
	{
		printf("exception DeleteAccountData: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception DeleteAccountData\n");
		return -1;
	}
}

int MongoDB::UpsertPushToken(int64_t index, const std::string& machine_id, const std::string& fcm_token, const std::string& platform, const std::string& email)
{
	if (index < 0 || machine_id.empty() || fcm_token.empty())
		return -1;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["PUSH_TOKENS"];

		mongocxx::options::update opts;
		opts.upsert(true);

		auto filter = make_document(
			kvp("INDEX", index),
			kvp("MachineId", machine_id));

		const std::string normalizedEmail = NormalizeEmail(email);
		bsoncxx::builder::basic::document setDoc;
		setDoc.append(
			kvp("INDEX", index),
			kvp("MachineId", machine_id),
			kvp("FcmToken", fcm_token),
			kvp("Platform", platform),
			kvp("UpdatedAt", bsoncxx::types::b_date(std::chrono::system_clock::now())));
		if (!normalizedEmail.empty())
			setDoc.append(kvp("Email", normalizedEmail));

		auto update = make_document(kvp("$set", setDoc.extract()));

		auto result = collection.update_one(filter.view(), update.view(), opts);
		return result ? 0 : -1;
	}
	catch (const std::exception& e)
	{
		printf("exception UpsertPushToken: %s\n", e.what());
		return -1;
	}
	catch (...)
	{
		printf("exception UpsertPushToken\n");
		return -1;
	}
}

std::vector<std::string> MongoDB::GetAccountPushTokens(int64_t index, const std::string& exclude_machine_id)
{
	std::vector<std::string> tokens;
	if (index < 0)
		return tokens;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["PUSH_TOKENS"];

		auto cursor = collection.find(document{} << "INDEX" << index << finalize);
		for (auto doc : cursor)
		{
			if (!doc["FcmToken"] || doc["FcmToken"].type() != bsoncxx::type::k_utf8)
				continue;

			if (!exclude_machine_id.empty() && doc["MachineId"] && doc["MachineId"].type() == bsoncxx::type::k_utf8)
			{
				auto mid = doc["MachineId"].get_utf8().value;
				if (exclude_machine_id.size() == mid.size() &&
					std::memcmp(exclude_machine_id.data(), mid.data(), mid.size()) == 0)
					continue;
			}

			auto tok = doc["FcmToken"].get_utf8().value;
			if (!tok.empty())
				tokens.emplace_back(tok.data(), tok.size());
		}
	}
	catch (const std::exception& e)
	{
		printf("exception GetAccountPushTokens: %s\n", e.what());
	}
	catch (...)
	{
		printf("exception GetAccountPushTokens\n");
	}
	return tokens;
}

std::vector<std::string> MongoDB::GetPushTokensForEmails(const std::vector<std::string>& emails, const std::string& exclude_machine_id)
{
	std::vector<std::string> tokens;
	if (emails.empty())
		return tokens;

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];
		auto collection = db["PUSH_TOKENS"];

		std::set<std::string> seenTokens;
		for (const auto& rawEmail : emails)
		{
			const std::string normalized = NormalizeEmail(rawEmail);
			if (normalized.empty())
				continue;

			auto cursor = collection.find(document{} << "Email" << normalized << finalize);
			for (auto doc : cursor)
			{
				if (!doc["FcmToken"] || doc["FcmToken"].type() != bsoncxx::type::k_utf8)
					continue;

				if (!exclude_machine_id.empty() && doc["MachineId"] && doc["MachineId"].type() == bsoncxx::type::k_utf8)
				{
					auto mid = doc["MachineId"].get_utf8().value;
					if (exclude_machine_id.size() == mid.size() &&
						std::memcmp(exclude_machine_id.data(), mid.data(), mid.size()) == 0)
						continue;
				}

				auto tok = doc["FcmToken"].get_utf8().value;
				if (tok.empty())
					continue;
				std::string tokenStr(tok.data(), tok.size());
				if (seenTokens.insert(tokenStr).second)
					tokens.push_back(std::move(tokenStr));
			}
		}
	}
	catch (const std::exception& e)
	{
		printf("exception GetPushTokensForEmails: %s\n", e.what());
	}
	catch (...)
	{
		printf("exception GetPushTokensForEmails\n");
	}
	return tokens;
}

#pragma region OMOK_FEATURE
int MongoDB::CalcRank(int count)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];

		auto collection_account = db["ACCOUNT"];
		auto collection_rank = db["RANK"];

		auto filter = bsoncxx::builder::stream::document{}
			<< "Win" << bsoncxx::builder::stream::open_document << "$gt" << 0 << bsoncxx::builder::stream::close_document
			<< bsoncxx::builder::stream::finalize;
		auto order = bsoncxx::builder::stream::document{} << "Win" << -1 << bsoncxx::builder::stream::finalize;
		auto opts = mongocxx::options::find{};
		opts.sort(order.view());
		opts.limit(count);

		auto cursor = collection_account.find(filter.view(), opts);

		std::vector<bsoncxx::document::value> rankDocs;
		rankDocs.reserve(static_cast<size_t>(count > 0 ? count : 1));
		auto bulk = collection_account.create_bulk_write();
		int irank = 1;

		auto readInt = [](const bsoncxx::document::view& d, const char* key) -> int
		{
			if (!d[key]) return 0;
			if (d[key].type() == bsoncxx::type::k_int32) return d[key].get_int32().value;
			if (d[key].type() == bsoncxx::type::k_int64) return static_cast<int>(d[key].get_int64().value);
			return 0;
		};
		auto readStr = [](const bsoncxx::document::view& d, const char* key) -> std::string
		{
			if (!d[key] || d[key].type() != bsoncxx::type::k_utf8) return std::string();
			auto sv = d[key].get_utf8().value;
			return std::string(sv.data(), sv.size());
		};

		for (auto doc : cursor)
		{
			if (!doc["INDEX"] || doc["INDEX"].type() != bsoncxx::type::k_int64)
				continue;

			const int64_t Index = doc["INDEX"].get_int64().value;
			const int win = readInt(doc, "Win");
			if (win <= 0)
				continue;

			bsoncxx::builder::stream::document rankDoc{};
			auto rankVal = rankDoc << "Rank" << irank
				<< "INDEX" << Index
				<< "Win" << win
				<< "Lose" << readInt(doc, "Lose")
				<< "Draw" << readInt(doc, "Draw")
				<< "Level" << readInt(doc, "Level")
				<< "Name" << readStr(doc, "Name")
				<< "PictureUrl" << readStr(doc, "PictureUrl")
				<< "Locale" << readStr(doc, "Locale")
				<< bsoncxx::builder::stream::finalize;
			rankDocs.push_back(std::move(rankVal));

			bsoncxx::builder::stream::document query{};
			auto qVal = query << "INDEX" << Index << bsoncxx::builder::stream::finalize;
			bsoncxx::builder::stream::document update{};
			auto uVal = update << "$set" << bsoncxx::builder::stream::open_document
				<< "Rank" << irank++
				<< bsoncxx::builder::stream::close_document
				<< bsoncxx::builder::stream::finalize;

			bulk.append(mongocxx::model::update_one(qVal.view(), uVal.view()));
		}

		collection_rank.drop();
		if (!rankDocs.empty())
		{
			collection_rank.insert_many(rankDocs);
			bulk.execute();
		}

		return 0;
	}
	catch (...)
	{
		printf("exception CalcRank \n");
		return -1;
	}
}

std::vector<MongoDB::RankRecord> MongoDB::RequestRank(int count)
{
	std::vector<RankRecord> list;
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];

		mongocxx::collection collection = db["RANK"];

		auto order = bsoncxx::builder::stream::document{} << "Rank" << 1 << bsoncxx::builder::stream::finalize;
		auto opts = mongocxx::options::find{};
		opts.sort(order.view());
		opts.limit(count);

		mongocxx::cursor cursor = collection.find({}, opts);
		for (bsoncxx::document::view doc : cursor)
		{
			RankRecord r;
			if (doc["Rank"] && doc["Rank"].type() == bsoncxx::type::k_int32)
				r.rank = doc["Rank"].get_int32().value;
			if (doc["INDEX"] && doc["INDEX"].type() == bsoncxx::type::k_int64)
				r.index = doc["INDEX"].get_int64().value;
			if (doc["Level"] && doc["Level"].type() == bsoncxx::type::k_int32)
				r.level = doc["Level"].get_int32().value;
			if (doc["Win"] && doc["Win"].type() == bsoncxx::type::k_int32)
				r.win = doc["Win"].get_int32().value;
			if (doc["Lose"] && doc["Lose"].type() == bsoncxx::type::k_int32)
				r.lose = doc["Lose"].get_int32().value;
			if (doc["Draw"] && doc["Draw"].type() == bsoncxx::type::k_int32)
				r.draw = doc["Draw"].get_int32().value;
			if (doc["Name"] && doc["Name"].type() == bsoncxx::type::k_utf8)
				r.name.assign(doc["Name"].get_utf8().value.data(), doc["Name"].get_utf8().value.size());
			if (doc["PictureUrl"] && doc["PictureUrl"].type() == bsoncxx::type::k_utf8)
				r.picUri.assign(doc["PictureUrl"].get_utf8().value.data(), doc["PictureUrl"].get_utf8().value.size());
			if (doc["Locale"] && doc["Locale"].type() == bsoncxx::type::k_utf8)
				r.country.assign(doc["Locale"].get_utf8().value.data(), doc["Locale"].get_utf8().value.size());

			list.push_back(std::move(r));
		}
	}
	catch (...)
	{
		printf("exception RequestRank \n");
	}
	return list;
}

int MongoDB::UpdaetPlayerScore(int64_t Index, int Win, int Lose, int Draw, int Level, int Score)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];

		auto serverQuery = db["ACCOUNT"].update_one(
			make_document(kvp("INDEX", Index)),
			make_document(
				kvp("$inc", make_document(
					kvp("Win", Win),
					kvp("Lose", Lose),
					kvp("Draw", Draw))),
				kvp("$set", make_document(
					kvp("Level", Level),
					kvp("Score", Score)))));

		if (!serverQuery)
		{
			printf("UpdaetPlayerScore  Index %I64d query failed \n", Index);
			return -1;
		}

		return 0;
	}
	catch (...)
	{
		printf("exception UpdaetPlayerScore \n");
		return -1;
	}
}

bool MongoDB::GetOmokStats(int64_t Index, int& Rank, int& Score, int& Win, int& Lose, int& Draw, int& Level, std::string& Name)
{
	Rank = 0;
	Score = 0;
	Win = 0;
	Lose = 0;
	Draw = 0;
	Level = 0;
	Name.clear();

	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];

		auto maybe_result = db["ACCOUNT"].find_one(document{} << "INDEX" << Index << finalize);
		if (!maybe_result)
			return false;

		const auto doc = maybe_result->view();
		if (doc["Rank"] && doc["Rank"].type() == bsoncxx::type::k_int32)
			Rank = doc["Rank"].get_int32().value;
		if (doc["Score"] && doc["Score"].type() == bsoncxx::type::k_int32)
			Score = doc["Score"].get_int32().value;
		if (doc["Win"] && doc["Win"].type() == bsoncxx::type::k_int32)
			Win = doc["Win"].get_int32().value;
		if (doc["Lose"] && doc["Lose"].type() == bsoncxx::type::k_int32)
			Lose = doc["Lose"].get_int32().value;
		if (doc["Draw"] && doc["Draw"].type() == bsoncxx::type::k_int32)
			Draw = doc["Draw"].get_int32().value;
		if (doc["Level"] && doc["Level"].type() == bsoncxx::type::k_int32)
			Level = doc["Level"].get_int32().value;
		if (doc["Name"] && doc["Name"].type() == bsoncxx::type::k_utf8)
			Name.assign(doc["Name"].get_utf8().value.data(), doc["Name"].get_utf8().value.size());

		return true;
	}
	catch (...)
	{
		printf("exception GetOmokStats \n");
		return false;
	}
}

void MongoDB::UpdateAccountProfile(int64_t Index, const std::string& pictureUrl, const std::string& locale, const std::string& defaultName)
{
	try
	{
		auto _client = GetPool().acquire();
		mongocxx::client& client = *_client;
		auto db = client[default_db_name];

		auto collection = db["ACCOUNT"];
		auto maybe_result = collection.find_one(document{} << "INDEX" << Index << finalize);
		if (!maybe_result)
			return;

		const auto doc = maybe_result->view();
		bsoncxx::builder::stream::document setDoc{};
		bool hasFields = false;

		if (!pictureUrl.empty())
		{
			setDoc << "PictureUrl" << pictureUrl;
			hasFields = true;
		}
		if (!locale.empty())
		{
			setDoc << "Locale" << locale;
			hasFields = true;
		}
		if (!defaultName.empty() && (!doc["Name"] || doc["Name"].type() != bsoncxx::type::k_utf8 || doc["Name"].get_utf8().value.empty()))
		{
			setDoc << "Name" << defaultName;
			hasFields = true;
		}

		if (hasFields)
		{
			bsoncxx::builder::stream::document update{};
			update << "$set" << setDoc.view();
			collection.update_one(make_document(kvp("INDEX", Index)), update.view());
		}
	}
	catch (...)
	{
		printf("exception UpdateAccountProfile \n");
	}
}
#pragma endregion OMOK_FEATURE

#pragma comment(lib, "Dbghelp.lib")

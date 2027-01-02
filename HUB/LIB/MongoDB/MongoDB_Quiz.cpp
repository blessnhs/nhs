// 성경 퀴즈(QUIZ 채널)의 오늘의 퀴즈 기록, 랭킹, 별명. 컬렉션 구조는 MongoDB.h 의 QUIZ_FEATURE 참고

#include "pch.h"
#include "framework.h"
#include "MongoDB.h"

#include <bsoncxx/builder/basic/array.hpp>
#include <map>
#include <mongocxx/exception/operation_exception.hpp>
#include <mongocxx/options/update.hpp>
#include <mongocxx/pipeline.hpp>

mongocxx::pool& SharedMongoPool();	// MongoDB.cpp

using bsoncxx::builder::basic::kvp;
using bsoncxx::builder::basic::make_document;

namespace
{
	constexpr int DuplicateKeyError = 11000;

	// 서버가 합계를 낼 때 정하는 숫자 형식에 상관없이 읽는다.
	int64_t ReadNumber(const bsoncxx::document::view& doc, const char* key)
	{
		const auto value = doc[key];
		if (!value)
			return 0;
		switch (value.type())
		{
		case bsoncxx::type::k_int32: return value.get_int32().value;
		case bsoncxx::type::k_int64: return value.get_int64().value;
		case bsoncxx::type::k_double: return static_cast<int64_t>(value.get_double().value);
		default: return 0;
		}
	}

	std::string ReadName(const bsoncxx::document::view& doc)
	{
		const auto value = doc["Name"];
		return value && value.type() == bsoncxx::type::k_utf8 ? std::string(value.get_utf8().value) : std::string();
	}

	int LogQuizFailure(const char* where)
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

int MongoDB::QuizFindUser(int64_t index, QuizUser& out)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		const auto doc = db["QUIZ_USERS"].find_one(make_document(kvp("_id", index)));
		if (!doc)
			return 1;
		out.name = ReadName(doc->view());
		out.streak = static_cast<int>(ReadNumber(doc->view(), "Streak"));
		out.lastDate = static_cast<int>(ReadNumber(doc->view(), "LastDate"));
		return 0;
	}
	catch (...)
	{
		return LogQuizFailure("QuizFindUser");
	}
}

int MongoDB::QuizSetName(int64_t index, const std::string& name)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		mongocxx::options::update options;
		options.upsert(true);
		db["QUIZ_USERS"].update_one(make_document(kvp("_id", index)),
			make_document(kvp("$set", make_document(kvp("Name", name)))), options);
		return 0;
	}
	catch (...)
	{
		return LogQuizFailure("QuizSetName");
	}
}

int MongoDB::QuizSaveResult(int date, int previousDate, int64_t index, int correct, int timeMs)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		try
		{
			// _id 가 날짜와 계정이라서 같은 날 두 번째 기록은 저장되지 않는다.
			db["QUIZ_DAILY"].insert_one(make_document(
				kvp("_id", std::to_string(date) + ":" + std::to_string(index)),
				kvp("INDEX", index),
				kvp("Correct", correct),
				kvp("TimeMs", static_cast<int64_t>(timeMs))));
		}
		catch (const mongocxx::operation_exception& e)
		{
			if (e.code().value() == DuplicateKeyError)
				return 1;
			throw;
		}

		QuizUser user;
		if (QuizFindUser(index, user) < 0)
			return -1;
		if (user.lastDate < date)
		{
			mongocxx::options::update options;
			options.upsert(true);
			db["QUIZ_USERS"].update_one(make_document(kvp("_id", index)),
				make_document(kvp("$set", make_document(
					kvp("Streak", user.lastDate == previousDate ? user.streak + 1 : 1),
					kvp("LastDate", date)))), options);
		}
		return 0;
	}
	catch (...)
	{
		return LogQuizFailure("QuizSaveResult");
	}
}

int MongoDB::QuizGetRanking(int firstDate, int lastDate, int64_t index, int limit, QuizRanking& out)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];

		// _id 가 "날짜:계정"이므로 기간을 _id 의 범위로 찾으면 인덱스를 따로 만들지 않아도 된다. ';' 는 ':' 바로 다음 글자다.
		mongocxx::pipeline pipeline;
		pipeline.match(make_document(kvp("_id", make_document(
			kvp("$gte", std::to_string(firstDate) + ":"), kvp("$lt", std::to_string(lastDate) + ";")))));
		pipeline.group(make_document(
			kvp("_id", "$INDEX"),
			kvp("Correct", make_document(kvp("$sum", "$Correct"))),
			kvp("TimeMs", make_document(kvp("$sum", "$TimeMs"))),
			kvp("Days", make_document(kvp("$sum", 1)))));
		pipeline.sort(make_document(kvp("Correct", -1), kvp("TimeMs", 1), kvp("_id", 1)));

		QuizRank last;
		for (const auto& doc : db["QUIZ_DAILY"].aggregate(pipeline))
		{
			QuizRank rank;
			rank.index = ReadNumber(doc, "_id");
			rank.correct = static_cast<int>(ReadNumber(doc, "Correct"));
			rank.timeMs = ReadNumber(doc, "TimeMs");
			rank.days = static_cast<int>(ReadNumber(doc, "Days"));
			++out.players;
			rank.rank = last.rank > 0 && last.correct == rank.correct && last.timeMs == rank.timeMs ? last.rank : out.players;
			if (out.players <= limit)
				out.top.push_back(rank);
			if (rank.index == index)
				out.mine = rank;
			last = rank;
		}

		std::vector<QuizRank*> shown;
		for (auto& rank : out.top)
			shown.push_back(&rank);
		if (out.mine.rank > 0)
			shown.push_back(&out.mine);
		if (limit <= 0 || shown.empty())
			return 0;

		bsoncxx::builder::basic::array ids;
		for (const QuizRank* rank : shown)
			ids.append(rank->index);
		std::map<int64_t, std::string> names;
		for (const auto& doc : db["QUIZ_USERS"].find(make_document(kvp("_id", make_document(kvp("$in", ids.extract()))))))
			names[ReadNumber(doc, "_id")] = ReadName(doc);
		for (QuizRank* rank : shown)
			rank->name = names[rank->index];
		return 0;
	}
	catch (...)
	{
		return LogQuizFailure("QuizGetRanking");
	}
}

int MongoDB::QuizDeleteUser(int64_t index)
{
	try
	{
		auto client = SharedMongoPool().acquire();
		auto db = (*client)[default_db_name];
		db["QUIZ_DAILY"].delete_many(make_document(kvp("INDEX", index)));
		db["QUIZ_USERS"].delete_one(make_document(kvp("_id", index)));
		return 0;
	}
	catch (...)
	{
		return LogQuizFailure("QuizDeleteUser");
	}
}

#include "StdAfx.h"
#include "PacketRegistry.h"
#include "QuizDays.h"
#include "CHANNEL.pb.h"
#include "QUIZ.pb.h"
#include <algorithm>

// =====================================================================
// 성경 퀴즈 패킷: 오늘의 퀴즈 상태, 기록 저장, 랭킹, 별명
// 문제는 앱이 날짜로 만들고 채점한다. HUB 는 날짜를 정하고, 하루 한 번만 기록을 받는다.
// 프로토콜은 PROTOCOL/QUIZ.proto, DB 는 LIB/MongoDB/MongoDB_Quiz.cpp
// =====================================================================

using namespace google;

// QUIZ 채널로 로그인한 유저의 패킷만 처리한다. 다른 앱에서 온 것은 무시한다.
#define QUIZ_CHANNEL_ONLY()	if (pPlayer->GetChannel() != ChannelQuiz) return

namespace
{
	constexpr int DailyQuestions = 10;		// 앱의 QuestionBank.DailyCount 와 같아야 한다
	constexpr int MinTimeMs = 5 * 1000;		// 이보다 빨리 풀었다고 해도 이 시간으로 적는다
	constexpr int MaxTimeMs = 60 * 60 * 1000;
	constexpr int MaxRanks = 50;
	constexpr int MinNameLetters = 2;
	constexpr int MaxNameLetters = 10;

	int64_t Today()
	{
		return QuizDays::DayNumber(std::chrono::duration_cast<std::chrono::seconds>(
			std::chrono::system_clock::now().time_since_epoch()).count());
	}

	std::string DisplayName(int64_t index, const std::string& name)
	{
		return name.empty() ? u8"게스트" + std::to_string(index) : name;
	}

	/** @brief 별명이 2~10글자의 올바른 UTF-8 이고, 보이지 않는 글자가 없는지 확인합니다. */
	bool IsValidName(const std::string& name)
	{
		int letters = 0;
		for (size_t i = 0; i < name.size(); ++letters)
		{
			const unsigned char first = static_cast<unsigned char>(name[i++]);
			const int more = first < 0x80 ? 0 : first >= 0xC2 && first < 0xE0 ? 1 : first >= 0xE0 && first < 0xF0 ? 2 :
				first >= 0xF0 && first < 0xF5 ? 3 : -1;
			if (more < 0)
				return false;
			unsigned code = more == 0 ? first : first & (0x3F >> more);
			for (int k = 0; k < more; ++k, ++i)
			{
				if (i >= name.size() || (static_cast<unsigned char>(name[i]) & 0xC0) != 0x80)
					return false;
				code = code << 6 | (static_cast<unsigned char>(name[i]) & 0x3F);
			}
			if ((more == 2 && code < 0x800) || (more == 3 && (code < 0x10000 || code > 0x10FFFF)) || (code >= 0xD800 && code < 0xE000))
				return false;
			const bool invisible = code < 0x20 || (code >= 0x7F && code <= 0xA0) || code == 0xAD || code == 0x115F || code == 0x1160 ||
				(code >= 0x2000 && code <= 0x200F) || (code >= 0x2028 && code <= 0x202F) || (code >= 0x205F && code <= 0x206F) ||
				code == 0x3000 || code == 0x3164 || code == 0xFEFF || code == 0xFFA0;
			if (invisible)
				return false;
		}
		return letters >= MinNameLetters && letters <= MaxNameLetters && name.front() != ' ' && name.back() != ' ';
	}

	/** @brief 오늘의 상태를 채웁니다. 0 = 성공, -1 = DB 오류 */
	int FillInfo(MongoDB& db, int64_t index, int64_t today, QUIZ_DAILY_INFO* info)
	{
		const int date = QuizDays::ToDate(today);
		MongoDB::QuizUser user;
		MongoDB::QuizRanking ranking;
		if (db.QuizFindUser(index, user) < 0 || db.QuizGetRanking(date, date, index, 0, ranking) != 0)
			return -1;

		info->set_var_date(date);
		info->set_var_done(ranking.mine.rank > 0);
		if (ranking.mine.rank > 0)
		{
			info->set_var_correct(ranking.mine.correct);
			info->set_var_time_ms(static_cast<int>(ranking.mine.timeMs));
			info->set_var_rank(ranking.mine.rank);
		}
		info->set_var_players(ranking.players);
		info->set_var_streak(user.lastDate >= QuizDays::ToDate(today - 1) ? user.streak : 0);
		info->set_var_name(DisplayName(index, user.name));
		return 0;
	}
}

HUB_PACKET(QUIZ_DAILY_REQ)
{
	QUIZ_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index](MongoDB& db)
	{
		QUIZ_DAILY_RES res;
		res.set_var_result(FillInfo(db, index, Today(), res.mutable_var_info()) == 0 ? QuizOk : QuizDbError);
		REPLY(res);
	});
}

HUB_PACKET(QUIZ_SUBMIT_REQ)
{
	QUIZ_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const int date = req.var_date();
	const int correct = req.var_correct();
	const int timeMs = (std::min)((std::max)(req.var_time_ms(), MinTimeMs), MaxTimeMs);

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, date, correct, timeMs](MongoDB& db)
	{
		// 자정 직전에 풀었거나 인터넷이 끊겨 늦게 보낸 기록도 받도록 어제까지는 받는다.
		const int64_t today = Today();
		const int64_t day = date == QuizDays::ToDate(today) ? today : date == QuizDays::ToDate(today - 1) ? today - 1 : -1;

		QUIZ_RESULT result = QuizOk;
		if (correct < 0 || correct > DailyQuestions)
			result = QuizBadRequest;
		else if (day < 0)
			result = QuizExpired;
		else if (db.QuizSaveResult(date, QuizDays::ToDate(day - 1), index, correct, timeMs) < 0)
			result = QuizDbError;

		QUIZ_SUBMIT_RES res;
		if ((result == QuizOk || result == QuizExpired) && FillInfo(db, index, today, res.mutable_var_info()) != 0)
			result = QuizDbError;
		res.set_var_result(result);
		REPLY(res);
	});
}

HUB_PACKET(QUIZ_RANKING_REQ)
{
	QUIZ_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const QUIZ_PERIOD period = req.var_period();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, period](MongoDB& db)
	{
		const int64_t today = Today();
		const int64_t last = period == QuizYesterday ? today - 1 : today;
		const int64_t first = period == QuizWeek ? QuizDays::Monday(today) : last;

		QUIZ_RANKING_RES res;
		res.set_var_period(period);
		MongoDB::QuizRanking ranking;
		if (db.QuizGetRanking(QuizDays::ToDate(first), QuizDays::ToDate(last), index, MaxRanks, ranking) != 0)
		{
			res.set_var_result(QuizDbError);
			REPLY(res);
			return;
		}

		if (ranking.mine.rank > 0 && std::none_of(ranking.top.begin(), ranking.top.end(),
			[index](const MongoDB::QuizRank& rank) { return rank.index == index; }))
			ranking.top.push_back(ranking.mine);

		res.set_var_result(QuizOk);
		res.set_var_players(ranking.players);
		for (const auto& from : ranking.top)
		{
			QUIZ_RANK* to = res.add_var_ranks();
			to->set_var_rank(from.rank);
			to->set_var_name(DisplayName(from.index, from.name));
			to->set_var_correct(from.correct);
			to->set_var_time_ms(from.timeMs);
			to->set_var_days(from.days);
			to->set_var_mine(from.index == index);
		}
		REPLY(res);
	});
}

HUB_PACKET(QUIZ_NAME_REQ)
{
	QUIZ_CHANNEL_ONLY();
	const INT64 index = pPlayer->GetDBIndex();
	const std::string name = req.var_name();

	Hub::PostDB(Client->GetMyDBTP(), [Client, frontSid, index, name](MongoDB& db)
	{
		QUIZ_NAME_RES res;
		res.set_var_result(!IsValidName(name) ? QuizBadName : db.QuizSetName(index, name) == 0 ? QuizOk : QuizDbError);
		REPLY(res);
	});
}

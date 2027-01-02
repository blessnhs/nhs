#pragma once

#include <cstdint>

// 오늘의 퀴즈가 쓰는 한국 날짜. Windows 나 DB 에 기대지 않으므로 따로 시험할 수 있다.
namespace QuizDays
{
	// 1970-01-01 부터 센 날 수 (한국 시간)
	inline int64_t DayNumber(int64_t utcSeconds)
	{
		return (utcSeconds + 9 * 60 * 60) / (24 * 60 * 60);
	}

	// 날 수 → 20270102
	inline int ToDate(int64_t dayNumber)
	{
		// 3월 1일에 시작하는 해로 세면 윤일이 맨 뒤에 와서 계산이 쉽다. 400년(146097일)마다 되풀이된다.
		const int64_t days = dayNumber + 719468;
		const int64_t era = days / 146097;
		const int64_t dayOfEra = days % 146097;
		const int64_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
		const int64_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
		const int64_t marchMonth = (5 * dayOfYear + 2) / 153;
		const int64_t day = dayOfYear - (153 * marchMonth + 2) / 5 + 1;
		const int64_t month = marchMonth < 10 ? marchMonth + 3 : marchMonth - 9;
		const int64_t year = yearOfEra + era * 400 + (month <= 2 ? 1 : 0);
		return static_cast<int>(year * 10000 + month * 100 + day);
	}

	// 그 주의 월요일
	inline int64_t Monday(int64_t dayNumber)
	{
		return dayNumber - (dayNumber + 3) % 7;	// 1970-01-01 은 목요일
	}
}

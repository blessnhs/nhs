#pragma once

#include "GSTimerJob.h"

/**
 * @brief 주기적 랭킹 갱신(RANK_TIMER) 스케줄링에 사용되는 타이머 작업 클래스입니다.
 */
class RankTimerJob : public GSFrames::GSTimerJob::GSTimerJob
{
public:
	/**
	 * @brief RankTimerJob 인스턴스를 생성합니다.
	 */
	RankTimerJob();

	/**
	 * @brief RankTimerJob 인스턴스를 소멸합니다.
	 */
	~RankTimerJob();


};
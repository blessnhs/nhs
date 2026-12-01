#pragma once

#include "GSTimerJob.h"

/**
 * @brief ContentsTimer에서 랭킹 갱신 작업(RANK_TIMER)을 표현하는 타이머 작업 클래스입니다.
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
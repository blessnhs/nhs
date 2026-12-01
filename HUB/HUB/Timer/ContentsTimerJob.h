#pragma once

#include "GSTimerJob.h"

/**
 * @brief 시스템 정기 점검(SYS_TIMER) 스케줄링에 사용되는 타이머 작업 클래스입니다.
 */
class ContentsTimerJob : public GSFrames::GSTimerJob::GSTimerJob
{
public:
	/**
	 * @brief ContentsTimerJob 인스턴스를 생성합니다.
	 */
	ContentsTimerJob();

	/**
	 * @brief ContentsTimerJob 인스턴스를 소멸합니다.
	 */
	~ContentsTimerJob();


};
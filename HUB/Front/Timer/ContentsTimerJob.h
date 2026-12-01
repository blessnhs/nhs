#pragma once

#include "GSTimerJob.h"

/**
 * @brief ContentsTimer에서 시스템 주기 작업(SYS_TIMER 등)을 표현하는 타이머 작업 클래스입니다.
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
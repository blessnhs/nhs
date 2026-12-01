#pragma once

#include "GSTimerJob.h"

/**
 * @brief SysTimer에서 주기적 시스템 타이머 이벤트를 예약하는 데 사용하는 타이머 작업 클래스입니다.
 */
class SysTimerJob : public GSFrames::GSTimerJob::GSTimerJob 
{
public:
	/**
	 * @brief SysTimerJob 객체를 생성합니다.
	 */
	SysTimerJob();

	/**
	 * @brief SysTimerJob 객체를 소멸합니다.
	 */
	virtual ~SysTimerJob();


};
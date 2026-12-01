#pragma once

#include "GSTimerQ.h"

#include <boost/pool/object_pool.hpp>

#include "ContentsTimerJob.h"

/**
 * @brief Front 서버의 주기적 시스템 및 랭킹 타이머 작업을 스케줄링하고 실행하는 타이머 큐 클래스입니다.
 */
class ContentsTimer : public GSFrames::GSTimerQ::GSTimerQ
{
public:
	/**
	 * @brief ContentsTimer 인스턴스를 생성하고 기반 타이머 큐를 초기화합니다.
	 */
	ContentsTimer();

	/**
	 * @brief ContentsTimer 인스턴스를 소멸합니다.
	 */
	~ContentsTimer();

	/**
	 * @brief 타이머 작업 종류를 구분하는 식별자 열거형입니다.
	 */
	enum {
		SYS_TIMER  = 1,
		RANK_TIMER ,
	};

	/**
	 * @brief 만료된 타이머 작업의 콜백 이벤트를 처리하고 해당 작업 객체를 해제합니다.
	 *
	 * @param Arg 실행할 타이머 작업 객체(ContentsTimerJob*)에 대한 포인터.
	 * @note 작업 ID가 SYS_TIMER이면 PROXYHUB.TryConnect()를 호출한 뒤 1000ms 후 재실행 작업을 다시 등록합니다.
	 */
	static void CALLBACK OnEvt(LPVOID Arg);

	/**
	 * @brief SYS_TIMER와 RANK_TIMER 초기 작업을 타이머 큐에 등록하여 주기적 실행을 시작합니다.
	 */
	void Start();

};

/**
 * @brief 프로세스 전역 ContentsTimer 싱글톤 인스턴스를 반환합니다.
 *
 * @return 정적 ContentsTimer 객체에 대한 참조.
 */
extern ContentsTimer &GetContentsTimer();
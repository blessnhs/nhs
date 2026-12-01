#pragma once

#include "GSTimerQ.h"

#include <boost/pool/object_pool.hpp>

#include "ContentsTimerJob.h"

/**
 * @brief 주기적인 유저 생존 점검(SYS_TIMER)과 랭킹 작업(RANK_TIMER)을 스케줄링하는 콘텐츠 타이머 클래스입니다.
 */
class ContentsTimer : public GSFrames::GSTimerQ::GSTimerQ
{
public:
	/**
	 * @brief 부모 타이머 큐(GSTimerQ::Initialize)를 초기화하며 ContentsTimer 인스턴스를 생성합니다.
	 */
	ContentsTimer();

	/**
	 * @brief ContentsTimer 인스턴스를 소멸합니다.
	 */
	~ContentsTimer();

	/**
	 * @brief 콘텐츠 타이머 작업의 종류를 구분하는 식별자 열거형입니다.
	 */
	enum {
		SYS_TIMER  = 1,
		RANK_TIMER ,
	};

	/**
	 * @brief 타이머 만료 시 호출되어 작업 ID에 따른 주기 작업을 실행하고 다음 타이머를 재등록합니다.
	 *
	 * @param Arg 만료된 GSTimerJob 객체 포인터(처리 완료 후 내부에서 delete로 해제).
	 * @note SYS_TIMER는 1분 주기로 PLAYERMGR.CheckUserList()를 실행하며, RANK_TIMER는 5분 주기로 DB 랭킹 작업을 예약합니다.
	 */
	static void CALLBACK OnEvt(LPVOID Arg);

	/**
	 * @brief SYS_TIMER와 RANK_TIMER 초기 타이머 작업을 생성하여 타이머 큐에 등록합니다.
	 */
	void Start();

};

/**
 * @brief 전역 ContentsTimer 싱글톤 인스턴스 참조를 반환합니다.
 *
 * @return ContentsTimer 전역 인스턴스 참조.
 */
extern ContentsTimer &GetContentsTimer();
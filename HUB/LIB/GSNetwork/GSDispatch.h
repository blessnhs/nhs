#pragma once

#include "GSTimerJob.h"

namespace GSFrames	{	namespace GSDispatch	{

typedef GSFrames::GSTimerJob::GSTimerJob	GSTimerJob;

/**
 * @brief 완료 포트에 등록하여 워커 스레드로 전달할 실행 작업의 `OVERLAPPED` 확장 컨텍스트입니다.
 */
struct _DispatchJob : public OVERLAPPED
{
	GSTimerJob  Job;
} ;

/**
 * @brief 작업을 I/O 완료 포트에 게시하고 전용 워커 스레드 풀에서 비동기로 실행하는 디스패처입니다.
 */
class GSDispatch : public GSGuard<GSDispatch>
{
public:
	/**
	 * @brief 완료 포트 핸들과 워커 스레드 개수를 기본값으로 초기화합니다.
	 */
	GSDispatch(void);
	/**
	 * @brief 디스패처 객체를 파괴합니다.
	 */
	~GSDispatch(void);

	HANDLE				m_Handle;
	DWORD				m_WTCnt;

	std::vector<HANDLE>	m_WTVector;

private:
	/**
	 * @brief 완료 포트에서 꺼낸 작업 객체의 콜백 함수를 실행하고 작업 메모리를 해제합니다.
	 *
	 * @param object 실행할 `_DispatchJob` 포인터. `nullptr`이면 즉시 반환합니다.
	 * @note 작업 소유권을 `std::unique_ptr`로 인수하여 실행 후 자동 해제하며, 내부 예외를 포착해 로그로 기록합니다.
	 */
	VOID		OnExecuteCallback(VOID *object);

public:
	/**
	 * @brief 작업의 소유권을 넘겨받아 완료 포트에 비동기 실행을 등록합니다.
	 *
	 * @param pJob 완료 포트에 게시할 동적 할당된 `_DispatchJob` 포인터.
	 * @note `PostQueuedCompletionStatus` 호출이 실패하면 메모리 누수를 막기 위해 `pJob`을 즉시 `delete`합니다.
	 */
	VOID		Exe(_DispatchJob *pJob);

public:
	/**
	 * @brief 작업 처리용 완료 포트를 생성하고 프로세서 수만큼 워커 스레드를 시작합니다.
	 *
	 * @return 완료 포트와 모든 워커 스레드 생성에 성공하면 `TRUE`, 실패하면 `FALSE`.
	 * @note 워커 스레드 생성 실패 시 내부적으로 `Termination()`을 호출해 정리합니다.
	 */
	BOOL		Initialize(VOID);
	/**
	 * @brief 모든 워커 스레드에 종료 신호를 보내고 스레드 종료 대기 후 완료 포트 핸들을 정리합니다.
	 *
	 * @return 정리 완료 시 항상 `TRUE`를 반환합니다.
	 */
	BOOL		Termination(VOID);
	
	/**
	 * @brief 완료 포트에서 작업을 반복 수신해 `OnExecuteCallback`으로 전달하는 워커 루프입니다.
	 *
	 * @note `OVERLAPPED`가 `NULL`인 종료 신호를 수신하면 루프를 종료합니다.
	 */
	VOID		WorkerThread2(VOID);
};

}	}
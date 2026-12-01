#pragma once

#include "GSTimerJob.h"


template <class T>
class GSGuard;

namespace GSFrames	{	namespace GSTimerQ	{

typedef GSFrames::GSTimerJob::GSTimerJob	GSTimerJob;

/**
 * @brief Windows Timer Queue를 이용해 등록된 타이머 작업의 만료를 주기적으로 검사하고 스레드 풀에서 실행하는 타이머 큐 클래스입니다.
 */
class GSTimerQ : public GSGuard<GSTimerQ>
{
public:
	typedef std::multimap<DWORD,GSTimerJob*>::iterator iterator;

public:
	/**
	 * @brief GSTimerQ 객체를 생성하고 최대 작업 스레드 수(MaxThread)를 초기화합니다.
	 */
	GSTimerQ(void);

	/**
	 * @brief GSTimerQ 객체를 소멸합니다.
	 */
	virtual ~GSTimerQ(void);

	/**
	 * @brief 완료 이벤트, Windows 타이머 큐 및 주기적 타이머를 생성하여 타이머 스케줄링을 시작합니다.
	 *
	 * @param frequence 타이머 만료 검사 주기 및 초기 지연 시간(밀리초 단위, 기본값 1000).
	 * @return 초기화에 성공하면 true(1)에 해당하는 값을 반환하며, CreateEvent 실패 시 1, CreateTimerQueue 실패 시 2, CreateTimerQueueTimer 실패 시 3을 반환합니다.
	 */
	int Initialize(int frequence=1000);

	/**
	 * @brief 타이머 작업을 만료 시각 기준으로 내부 멀티맵에 추가합니다.
	 *
	 * @param pJob 등록할 GSTimerJob 포인터.
	 * @return 등록에 성공하면 true, pJob이 NULL이면 false.
	 */
	bool AddTimerJob(GSTimerJob *pJob);

	/**
	 * @brief 내부 멀티맵에서 지정한 타이머 작업과 일치하는 모든 항목을 제거합니다.
	 *
	 * @param pJob 제거할 GSTimerJob 포인터.
	 * @return 제거 처리가 완료되면 true, pJob이 NULL이면 false.
	 */
	bool DelTimerJob(GSTimerJob *pJob);

	/**
	 * @brief 현재 시각(GetTickCount)을 기준으로 만료된 타이머 작업을 찾아 스레드 풀 작업 항목으로 디스패치합니다.
	 *
	 * @param arg 대상 GSTimerQ 인스턴스 포인터.
	 * @note 만료된 작업은 QueueUserWorkItem으로 실행 예약된 뒤 큐에서 제거되며, NULL 작업이나 콜백이 NULL인 항목도 정리됩니다.
	 */
	static VOID CALLBACK SendMessage(LPVOID arg);

	/**
	 * @brief 현재 타이머 큐에 대기 중인 작업 개수를 반환합니다.
	 *
	 * @return 등록되어 있는 타이머 작업 수.
	 */
	int GetSize() { return (int)m_TimeJobList.size(); }

	/**
	 * @brief Windows 타이머 큐에서 주기적으로 호출되는 만료 콜백 함수입니다.
	 *
	 * @param lpParam 대상 GSTimerQ 인스턴스 포인터.
	 * @note 내부적으로 SendMessage를 호출하여 만료된 작업을 처리합니다.
	 */
	static VOID CALLBACK Expine(PVOID lpParam);

protected:
	
	HANDLE hTimer;
	HANDLE hTimerQueue;
	HANDLE gDoneEvent;

public:
	int    MaxThread;
	// [LOCKFIX] 사용하지 않던 CRITICAL_SECTION cs 제거
protected:
//	tbb::concurrent_queue<GSTimerJob*> m_TimeJobList;
	// [LOCKFIX] map -> multimap: 같은 만료 시각의 작업을 키 충돌 회피 루프 없이 그대로 넣을 수 있다
	std::multimap<DWORD,GSTimerJob*> m_TimeJobList;

	
};

}	}
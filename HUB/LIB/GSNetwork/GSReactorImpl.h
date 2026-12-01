#pragma once

#include "GSObject.h"
#include "IHandler.h"
#include "./IMessage.h"

#include <condition_variable>
#include <deque>
#include <mutex>

namespace GSFrames	{	namespace GSReactorImpl	{

/**
 * @brief 단일 작업 큐(`m_JobList`)와 전용 디스패치 스레드로 메시지 핸들러(`IHandler::OnEvt`)를 순차 실행하는 Reactor 구현 클래스입니다.
 *
 * @note 큐 연산은 `m_QueueMutex`와 `m_QueueCv`로 스레드 안전하게 동기화합니다.
 */
class GSReactorImpl
{
public:
	/**
	 * @brief 중지 플래그(`m_Stopped`)를 `false`, 스레드 핸들(`m_hThread`)을 `NULL`로 초기화합니다.
	 */
	GSReactorImpl(void);
	/**
	 * @brief `Terminate()`를 호출하여 이벤트 스레드를 안전하게 종료하고 핸들을 정리합니다.
	 */
	~GSReactorImpl(void);

	/**
	 * @brief 중지 상태를 해제하고 `_HandleEvent()`를 실행하는 전용 워커 스레드를 시작합니다.
	 *
	 * @return 스레드 생성에 성공하면 `0`, `_beginthreadex` 호출이 실패하면 `1`.
	 */
	virtual int Initialize();
	/**
	 * @brief 중지 플래그를 설정해 워커 스레드를 깨우고 남은 작업 처리 후 스레드 종료를 대기하며 핸들을 닫습니다.
	 *
	 * @note 워커 스레드 자기 자신에서 호출된 경우에는 `WaitForSingleObject`를 생략하여 교착을 방지합니다.
	 */
	virtual void Terminate();
	
	/**
	 * @brief 메시지를 작업 큐 끝에 추가하고 대기 중인 워커 스레드를 깨웁니다.
	 *
	 * @param Msg 등록할 메시지 객체의 공유 포인터.
	 * @return 등록에 성공하면 `true`, 이미 중지 상태(`m_Stopped`)이면 `false`.
	 */
	virtual bool Register(IMessagePtr Msg);
	/**
	 * @brief 지정한 메시지의 제거를 요청합니다.
	 *
	 * @param Msg 제거 대상 메시지 객체의 공유 포인터.
	 * @return 항상 `true`를 반환합니다.
	 * @note 현재 기본 구현은 별도의 제거 동작을 수행하지 않는 스텁입니다.
	 */
	virtual bool Remove(IMessagePtr Msg);

	/**
	 * @brief 작업 큐의 선두에서 메시지 하나를 꺼내 반환합니다.
	 *
	 * @return 꺼낸 메시지의 공유 포인터. 큐가 비어 있으면 빈 `IMessagePtr`를 반환합니다.
	 * @note `m_QueueMutex`를 획득하여 스레드 안전하게 큐에서 제거합니다.
	 */
	IMessagePtr GetMsg();

	std::mutex					m_QueueMutex;
	std::condition_variable		m_QueueCv;
	std::deque<IMessagePtr>		m_JobList;
	bool						m_Stopped;

	HANDLE						m_hThread;

	/**
	 * @brief 작업 큐에서 메시지를 반복적으로 대기·수신하여 각 메시지의 `pHandler->OnEvt()`를 호출하는 워커 루프입니다.
	 *
	 * @note `m_Stopped`가 `true`이고 `m_JobList`가 모두 비워지면 루프를 종료합니다.
	 */
	virtual void _HandleEvent();

	friend unsigned int __stdcall HandleEvent(LPVOID parameter);

};

}	}

#pragma once

#include "IHandler.h"
#include "./IMessage.h"
#include "ICommand.h"
#include "SRWLock.h"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>


namespace GSFrames	{	namespace GSProactorImpl	{

/**
 * @brief 작업 타입별 큐(`JobQueue`)와 워커 스레드 풀을 실제로 구현하는 Proactor 구현 클래스입니다.
 *
 * @note 큐 맵 접근은 `SRWLock`(`m_MapLock`)으로, 각 큐의 삽입·대기는 큐별 `std::mutex`와 `std::condition_variable`로 동기화합니다.
 */
class GSProactorImpl
{
public:
	/**
	 * @brief 내부 스레드 카운트와 상태를 초기값으로 설정합니다.
	 */
	GSProactorImpl(void);
	/**
	 * @brief 모든 워커 스레드를 안전하게 종료(`Remove()`)한 뒤 작업 큐 맵을 비웁니다.
	 */
	~GSProactorImpl(void);

	/**
	 * @brief 입력 스레드 수를 기록하고 중지 플래그(`m_Stopping`)를 해제합니다.
	 *
	 * @param InputTheadCnt 설정할 입력 스레드 수.
	 * @return 항상 `true`를 반환합니다.
	 */
	virtual bool Create(int InputTheadCnt);
	/**
	 * @brief 지정한 작업 타입의 큐를 준비하고 해당 큐를 소비할 워커 스레드를 `TCnt`개 생성합니다.
	 *
	 * @param Type 워커 스레드가 처리할 작업 큐 타입 식별자.
	 * @param TCnt 생성할 워커 스레드 개수.
	 * @return 모든 워커 스레드 생성에 성공하면 `true`, `_beginthreadex` 호출이 실패하면 `false`.
	 * @note 스레드 생성 실패 시 할당한 인자 객체를 해제하고 로그를 남깁니다.
	 */
	virtual bool Activate(int Type,int TCnt);
	/**
	 * @brief 메시지의 `Type`을 키로 사용하여 해당 작업 큐에 메시지를 등록합니다.
	 *
	 * @param msg 등록할 메시지 객체의 공유 포인터.
	 * @return 등록에 성공하면 `true`, `msg`가 `NULL`이거나 종료 중이면 `false`.
	 */
	virtual bool RegisterCommand(IMessagePtr msg);
	
	/**
	 * @brief 지정한 타입의 작업 큐에 메시지를 추가하고 대기 중인 워커 스레드 하나를 깨웁니다.
	 *
	 * @param Type 메시지를 삽입할 작업 큐 타입 식별자.
	 * @param Msg 실행할 메시지 객체의 공유 포인터.
	 * @return 등록에 성공하면 `true`, 중지 플래그가 설정되었거나 대상 큐가 중지 상태이면 `false`.
	 * @note `m_Stopping` 확인 후 대상 큐의 `Mutex`를 잠그고 `Queue` 끝에 추가한 뒤 `Cv.notify_one()`을 호출합니다.
	 */
	virtual bool Register(int Type,IMessagePtr Msg);
	/**
	 * @brief 중지 플래그를 설정하고 모든 작업 큐와 워커 스레드를 깨워 종료될 때까지 대기합니다.
	 *
	 * @return 정리가 완료되면 항상 `true`를 반환합니다.
	 * @note 호출 스레드 자신과 동일한 스레드 ID의 핸들은 대기하지 않고 핸들만 닫아 자기 대기 교착을 방지합니다.
	 */
	virtual bool Remove();
	/**
	 * @brief 지정한 큐에서 메시지가 도착하거나 중지될 때까지 대기한 뒤 메시지 하나를 꺼내 `Execute()`를 호출합니다.
	 *
	 * @param ProcId 작업을 소비할 큐 타입 식별자.
	 * @return 계속 다음 이벤트를 대기해야 하면 `true`, 큐가 중지되고 남아 있는 작업이 없으면 `false`.
	 * @note `Execute()` 실행 중 발생하는 C++ 예외를 포착해 로그로 기록하므로 워커 스레드가 비정상 종료되지 않습니다.
	 */
	virtual bool Handle_Event(int ProcId);

protected:
	/**
	 * @brief 작업 타입별로 메시지와 동기화 프리미티브를 보관하는 스레드 안전 작업 큐 구조체입니다.
	 */
	struct JobQueue
	{
		std::mutex Mutex;
		std::condition_variable Cv;
		std::deque<IMessagePtr> Queue;
		bool Stopped = false;
	};

	/**
	 * @brief 지정한 타입의 `JobQueue`를 조회하며, 존재하지 않으면 새로 생성하여 등록합니다.
	 *
	 * @param Type 조회 또는 생성할 작업 큐 타입 식별자.
	 * @return 해당 타입에 매핑된 `JobQueue`의 공유 포인터.
	 * @note 빠른 경로는 `ReadLockGuard`로 조회하고, 없을 때만 `WriteLockGuard`를 획득해 이중 확인 후 생성합니다. 이미 중지 상태이면 새 큐의 `Stopped`를 `true`로 설정합니다.
	 */
	std::shared_ptr<JobQueue> GetJobQueue(int Type);

	SRWLock													m_MapLock;
	std::unordered_map<int, std::shared_ptr<JobQueue>>		m_JobMap;

	std::mutex												m_ThreadLock;
	std::vector<HANDLE>										m_WorkerThreads;
	std::atomic<bool>										m_Stopping{ false };

	int														m_InputThreadCnt;

	//id에 해당하는 map id에서 데이터를 꺼내 처리한다.
	friend unsigned int __stdcall ExecuteThread(LPVOID parameter);
};

}	}

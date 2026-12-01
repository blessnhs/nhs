#pragma once

#include "GSProactorImpl.h"


namespace GSFrames	{	namespace GSProactor	{

using namespace std;
typedef GSFrames::GSProactorImpl::GSProactorImpl GSProactorImpl;

/**
 * @brief 비동기 작업 큐와 워커 스레드 풀을 관리하는 Proactor 패턴의 추상 브리지 클래스입니다.
 *
 * @note 실제 큐 관리 및 스레드 실행은 내부 `m_ProactorImpl` 구현 객체에 위임하며, 소멸 시 `m_ProactorImpl`을 해제합니다.
 */
class GSProactor : public GSGuard<GSProactor> 
{
public:
	/**
	 * @brief 지정한 Proactor 구현 객체를 소유하는 `GSProactor` 인스턴스를 생성합니다.
	 *
	 * @param ProactorImpl 실제 작업 큐와 워커 스레드를 수행할 `GSProactorImpl` 포인터.
	 * @note 이 인스턴스가 `ProactorImpl`의 소유권을 가지며 소멸자에서 `delete`합니다.
	 */
	GSProactor(GSProactorImpl *ProactorImpl);
	/**
	 * @brief 소유 중인 `m_ProactorImpl` 구현 객체를 해제합니다.
	 */
	~GSProactor(void);

	/**
	 * @brief Proactor의 입력 스레드 수를 설정하고 실행 준비 상태로 초기화합니다.
	 *
	 * @param InputTheadCnt 설정할 입력 스레드 수.
	 * @return 초기화에 성공하면 `true`, 실패하면 `false`.
	 */
	virtual bool Create(int InputTheadCnt);
	/**
	 * @brief 지정한 작업 타입 큐에 대해 워커 스레드를 생성하고 활성화합니다.
	 *
	 * @param Type 워커 스레드가 소비할 작업 큐 타입 식별자.
	 * @param TCnt 생성할 워커 스레드 개수.
	 * @return 모든 워커 스레드 생성에 성공하면 `true`, 실패하면 `false`.
	 */
	virtual bool Activate(int Type,int TCnt);
	/**
	 * @brief 메시지의 `Type` 필드에 해당하는 작업 큐에 실행 명령을 등록합니다.
	 *
	 * @param msg 등록할 메시지 객체의 공유 포인터.
	 * @return 큐 등록에 성공하면 `true`, 메시지가 `NULL`이거나 종료 중이면 `false`.
	 */
	virtual bool RegisterCommand(IMessagePtr msg);
	
protected:

	/**
	 * @brief 지정한 타입의 작업 큐에 메시지를 추가합니다.
	 *
	 * @param Type 메시지를 삽입할 작업 큐 타입 식별자.
	 * @param Msg 큐에 등록할 메시지 객체의 공유 포인터.
	 * @return 등록에 성공하면 `true`, 종료 중이면 `false`.
	 */
	virtual bool Register(BYTE Type,IMessagePtr Msg);
	/**
	 * @brief 모든 작업 큐를 중지하고 실행 중인 워커 스레드 종료를 대기하여 정리합니다.
	 *
	 * @return 정리가 완료되면 `true`.
	 */
	virtual bool Remove();
	/**
	 * @brief 지정한 큐 식별자에서 작업 하나를 꺼내 실행합니다.
	 *
	 * @param ProcId 작업을 소비할 큐 식별자.
	 * @return 작업을 처리하고 계속 루프를 유지해야 하면 `true`, 큐가 중지되고 비어 종료해야 하면 `false`.
	 */
	virtual bool Handle_Event(BYTE ProcId);

	GSProactorImpl	*m_ProactorImpl;

	
};

}	}


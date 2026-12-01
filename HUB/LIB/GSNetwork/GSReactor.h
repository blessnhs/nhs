#pragma once

#include "GSReactorImpl.h"


namespace GSFrames	{	namespace GSReactor	{

/**
 * @brief 단일 이벤트 큐와 디스패치 스레드를 추상화하는 Reactor 패턴의 브리지 클래스입니다.
 *
 * @note 모든 연산을 내부 `m_ReactorImpl`에 위임하며, 소멸자에서 `m_ReactorImpl`을 직접 해제하지 않으므로 수명 관리는 호출자 측에서 책임집니다.
 */
class GSReactor : public GSGuard<GSReactor> 
{
public:
	/**
	 * @brief 지정한 Reactor 구현 객체를 연결하여 `GSReactor`를 생성합니다.
	 *
	 * @param pimpl 실제 이벤트 큐와 워커 스레드를 처리할 `GSReactorImpl` 포인터.
	 */
	GSReactor(GSFrames::GSReactorImpl::GSReactorImpl *pimpl);
	/**
	 * @brief `GSReactor` 객체를 파괴합니다.
	 *
	 * @note `m_ReactorImpl` 포인터는 자동으로 `delete`되지 않습니다.
	 */
	~GSReactor(void);

	/**
	 * @brief 내부 Reactor 구현의 이벤트 처리 스레드를 시작합니다.
	 *
	 * @return 초기화에 성공하면 `0`, 스레드 생성 실패 시 `1`.
	 */
	virtual int Initialize();
	/**
	 * @brief 내부 Reactor 구현의 이벤트 처리 스레드를 중지하고 정리합니다.
	 */
	virtual void Terminate();

	/**
	 * @brief 처리할 메시지를 내부 Reactor 큐에 등록합니다.
	 *
	 * @param Msg 큐에 추가할 메시지 객체의 공유 포인터.
	 * @return 등록에 성공하면 `true`, 중지 상태이면 `false`.
	 */
	virtual bool Register(IMessagePtr Msg);
	/**
	 * @brief 지정한 메시지의 제거를 내부 Reactor 구현에 요청합니다.
	 *
	 * @param Msg 제거 대상 메시지 객체의 공유 포인터.
	 * @return 내부 구현의 반환값(현재 기본 구현은 항상 `true`).
	 */
	virtual bool Remove(IMessagePtr Msg);

protected:

	GSFrames::GSReactorImpl::GSReactorImpl		*m_ReactorImpl;

};

}	}
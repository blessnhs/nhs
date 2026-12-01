#pragma once

#include "GSObject.h"
#include "IFactory.h"
#include "IGSContainer.h"
#include "IProcess.h"
#include "IResponse.h"

/**
 * @brief 객체의 생성(`IFactory`), 저장(`IContainer`), 비동기 응답 처리(`IResponse`) 및 이벤트·조회를 통합하는 제네릭 매니저 인터페이스입니다.
 */
template<class T>
class IManager : public IFactory<T> ,public IContainer<T>,	public IResponse
{
public:
	/**
	 * @brief 매니저 인터페이스를 생성합니다.
	 */
	IManager(void)  {}
	/**
	 * @brief 매니저 인터페이스를 파괴합니다.
	 */
	~IManager(void) {}

	/**
	 * @brief 매니저로 전달된 이벤트를 처리하는 순수 가상 메서드입니다.
	 *
	 * @param Arg 이벤트 처리에 필요한 사용자 정의 인자 포인터.
	 */
	virtual void OnEvt(LPVOID Arg) = 0;
	/**
	 * @brief 식별자에 해당하는 관리 대상 객체 참조를 조회하는 순수 가상 메서드입니다.
	 *
	 * @param Id 조회할 대상 객체의 32비트 식별자.
	 * @return 해당 식별자에 매핑된 `T` 객체 참조.
	 */
	virtual T &Get(DWORD Id) = 0;

};


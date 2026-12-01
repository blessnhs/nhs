#pragma once

/**
 * @brief 타입 `T`의 이벤트를 전달받아 처리하는 제네릭 이벤트 핸들러 인터페이스입니다.
 *
 * @note `GSObject`를 상속하여 프레임워크의 객체 식별 및 관리 체계와 연동됩니다.
 */
template<class T>
class IHandler : public GSNetwork::GSObject::GSObject
{
public:
	/**
	 * @brief 이벤트 핸들러 인터페이스를 생성합니다.
	 */
	IHandler() {}
	/**
	 * @brief 이벤트 핸들러 인터페이스의 가상 소멸자입니다.
	 */
	virtual  ~IHandler(){}

	/**
	 * @brief 전달받은 이벤트 인자에 대한 실제 처리 로직을 수행하는 순수 가상 메서드입니다.
	 *
	 * @param Arg 처리할 이벤트 인자.
	 */
	virtual void OnEvt(T Arg) = 0;
};
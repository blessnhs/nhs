#pragma once

/**
 * @brief 타입 코드에 따라 `T` 객체의 생성과 소멸을 추상화하는 제네릭 팩토리 인터페이스입니다.
 */
template<class T>
class IFactory
{
public:
	/**
	 * @brief 팩토리 인터페이스를 생성합니다.
	 */
	IFactory(void)   {}
	/**
	 * @brief 팩토리 인터페이스를 파괴합니다.
	 */
	~IFactory(void)  {}

	/**
	 * @brief 지정한 타입 식별자에 해당하는 `T` 인스턴스를 생성하여 반환하는 순수 가상 메서드입니다.
	 *
	 * @param Type 생성할 객체의 세부 타입 식별자.
	 * @return 생성된 `T` 객체에 대한 참조.
	 */
	virtual T &Create(WORD Type) = 0;
	/**
	 * @brief 팩토리를 통해 생성된 `T` 인스턴스를 정리 및 해제하는 순수 가상 메서드입니다.
	 *
	 * @param obj 해제할 `T` 객체 참조.
	 */
	virtual void Destroy(T &obj) = 0;
};


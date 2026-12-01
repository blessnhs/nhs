#pragma once

#include "GSObject.h"

typedef GSNetwork::GSObject::GSObject GSObject;

/**
 * @brief 객체 `T`의 추가, 삭제, ID 기반 검색 기능을 정의하는 제네릭 컨테이너 인터페이스입니다.
 */
template<class T>
class IContainer
{
public:
	/**
	 * @brief 컨테이너 인터페이스를 생성합니다.
	 */
	IContainer(void)  {}
	/**
	 * @brief 컨테이너 인터페이스를 파괴합니다.
	 */
	~IContainer(void) {}

	/**
	 * @brief 지정한 객체를 컨테이너에 추가하는 순수 가상 메서드입니다.
	 *
	 * @param pObj 컨테이너에 등록할 객체 참조.
	 * @return 추가에 성공하면 `true`, 중복 등으로 실패하면 `false`.
	 */
	virtual bool Add(T &pObj) = 0;
	/**
	 * @brief 지정한 객체를 컨테이너에서 제거하는 순수 가상 메서드입니다.
	 *
	 * @param pObj 컨테이너에서 삭제할 객체 참조.
	 * @return 제거에 성공하면 `true`, 대상이 존재하지 않거나 실패하면 `false`.
	 */
	virtual bool Del(T &pObj) = 0;
	/**
	 * @brief 64비트 식별자로 컨테이너에서 객체를 검색하는 순수 가상 메서드입니다.
	 *
	 * @param Id 검색할 객체의 고유 식별자.
	 * @return 일치하는 객체(또는 파생 구현이 정의한 빈/기본 값).
	 */
	virtual T Search(INT64 Id) = 0;
};



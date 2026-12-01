#pragma once

#include "GSObject.h"

typedef GSNetwork::GSObject::GSObject GSObject;

/**
 * @brief 네트워크 프레임워크에서 플레이어 엔티티의 공통 기반을 정의하는 클래스입니다.
 */
class IPlayer : public GSObject
{
public:
	/**
	 * @brief 플레이어 기본 객체를 생성합니다.
	 */
	IPlayer(void);
	/**
	 * @brief 플레이어 기본 객체를 파괴합니다.
	 */
	~IPlayer(void);

	/**
	 * @brief 플레이어와 연관된 계정 정보의 확장 기반이 되는 중첩 클래스입니다.
	 */
	class Account
	{
	public:
		/**
		 * @brief 계정 객체를 생성합니다.
		 */
		Account() {}
		/**
		 * @brief 계정 객체를 파괴합니다.
		 */
		~Account() {}
	};
};


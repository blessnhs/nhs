#pragma once

#include "IProcess.h"
#include "GSClient.h"

namespace GSNetwork {	namespace Adapt	{

/**
 * @brief 네트워크 대상 유형(플레이어 및 서버 구분)을 정의하는 어댑터 클래스입니다.
 */
class Adapt
{
public:
	/**
	 * @brief Adapt 객체를 생성합니다.
	 */
	Adapt(void);

	/**
	 * @brief Adapt 객체를 소멸합니다.
	 */
	~Adapt(void);

	/**
	 * @brief 네트워크 어댑터의 대상 엔티티 유형을 나타내는 열거형입니다.
	 */
	enum E_TYPE
	{
		PLAYER=0,
		_SERVER_1,
		_SERVER_2,
		_SERVER_3,
		_SERVER_4,
	};
};

}	}
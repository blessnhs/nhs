#pragma once

#include "./IMessage.h"
#include "MSG_PLAYER.h"

/**
 * @brief 세부 유형(SubType)을 갖는 플레이어 관련 메시지의 기본 클래스입니다.
 */
class MSG_PLAYER : public IMessage 
{
public:
	/**
	 * @brief MSG_PLAYER 객체를 생성합니다.
	 */
	MSG_PLAYER() {}

	/**
	 * @brief MSG_PLAYER 객체를 소멸합니다.
	 */
	virtual  ~MSG_PLAYER(){}

	BYTE SubType;
};

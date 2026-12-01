#pragma once

#include "ICommand.h"
#include "./IMessage.h"
#include "GSServer.h"

namespace GSNetwork	{

/**
 * @brief 시스템 타이머에 의해 주기적으로 실행되어 클라이언트 생존 시간(AliveTime)을 점검하는 메시지 클래스입니다.
 */
class MSG_PLAYER_TIME :  public IMessage
{
public:
	/**
	 * @brief MSG_PLAYER_TIME 객체를 생성합니다.
	 */
	MSG_PLAYER_TIME();

	/**
	 * @brief MSG_PLAYER_TIME 객체를 소멸합니다.
	 */
	virtual ~MSG_PLAYER_TIME();

	/**
	 * @brief 대상 서버의 클라이언트 매니저에서 CheckAliveTime을 호출하여 클라이언트 생존 상태를 점검합니다.
	 *
	 * @param Param 실행 컨텍스트 인자(구현에서 사용하지 않음).
	 */
	virtual void Execute(LPVOID Param);

	/**
	 * @brief 메시지 실행 취소 인터페이스 구현입니다.
	 *
	 * @note 현재 구현에서는 아무 동작도 수행하지 않습니다.
	 */
	void Undo(){}

	GSServer::GSServer *pServer;
};

typedef boost::shared_ptr<MSG_PLAYER_TIME> MSG_PLAYER_TIME_PTR;

}
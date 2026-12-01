#pragma once

#include "ICommand.h"
#include "GSClient.h"
#include "./IMessage.h"

namespace GSNetwork	{

/**
 * @brief 새 클라이언트 접속 수락 이벤트를 서버의 Accept 처리로 전달하는 메시지 클래스입니다.
 */
class MSG_PLAYER_ACCEPT : public IMessage
{
public:
	/**
	 * @brief MSG_PLAYER_ACCEPT 객체를 생성합니다.
	 */
	MSG_PLAYER_ACCEPT();

	/**
	 * @brief MSG_PLAYER_ACCEPT 객체를 소멸합니다.
	 */
	virtual ~MSG_PLAYER_ACCEPT();

	GSCLIENT_PTR		pClient;

	/**
	 * @brief 접속한 클라이언트의 생존 시각을 갱신하고 소속 서버의 Accept 메서드를 호출합니다.
	 *
	 * @param Param 실행 컨텍스트 인자(구현에서 사용하지 않음).
	 */
	void Execute(LPVOID Param);

	/**
	 * @brief 메시지 실행 취소 인터페이스 구현입니다.
	 *
	 * @note 현재 구현에서는 아무 동작도 수행하지 않습니다.
	 */
	void Undo(){}
};

typedef boost::shared_ptr<MSG_PLAYER_ACCEPT> MSG_PLAYER_ACCEPT_PTR;

}
#pragma once

#include "GSClient.h"
#include "./IMessage.h"
#include "GSClient.h"

namespace GSNetwork	{

/**
 * @brief 클라이언트가 수신한 TCP 패킷을 처리하도록 전달하는 메시지 클래스입니다.
 */
class MSG_PLAYER_PACKET : public IMessage
{
public:
	/**
	 * @brief MSG_PLAYER_PACKET 객체를 생성합니다.
	 */
	MSG_PLAYER_PACKET();

	/**
	 * @brief MSG_PLAYER_PACKET 객체를 소멸합니다.
	 */
	virtual ~MSG_PLAYER_PACKET();

	GSCLIENT_PTR pClient;

	/**
	 * @brief 대상 클라이언트의 ProcPacket 메서드를 호출하여 수신 패킷을 처리합니다.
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

typedef boost::shared_ptr<MSG_PLAYER_PACKET> MSG_PLAYER_PACKET_PTR;

}
#pragma once

#include "ICommand.h"
#include "GSClient.h"
#include "./IMessage.h"

/**
 * @brief UDP 소켓 수신 큐에 쌓인 패킷을 꺼내 클라이언트의 패킷 처리 핸들러로 전달하는 메시지 클래스입니다.
 */
class MSG_PACKET_UDP : public IMESSAGE
{
public:
	/**
	 * @brief MSG_PACKET_UDP 객체를 생성합니다.
	 */
	MSG_PACKET_UDP();

	/**
	 * @brief MSG_PACKET_UDP 객체를 소멸합니다.
	 */
	virtual ~MSG_PACKET_UDP(){}

	GSCLIENT_PTR		pClient;

	/**
	 * @brief 대상 클라이언트의 UDP 패킷 큐에서 대기 중인 모든 패킷을 꺼내 처리 핸들러(Process)로 전달합니다.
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

typedef boost::shared_ptr<MSG_PACKET_UDP> MSG_PACKET_UDP_PTR;
#pragma once
#include "ICommand.h"
#include "GSPacketTCP.h"
#include "IProcess.h"
#include "GSClient.h"
#include "./IMessage.h"

typedef GSNetwork::GSSocket::GSPacket::GSPacketTCP::GSPacketTCP GSPacketTCP;

namespace GSNetwork	{

/**
 * @brief 클라이언트 연결 종료 이벤트를 서버의 Disconnect 처리로 전달하는 메시지 클래스입니다.
 */
class MSG_PLAYER_CLOSE :  public IMessage 
{
public:
	/**
	 * @brief MSG_PLAYER_CLOSE 객체를 생성합니다.
	 */
	MSG_PLAYER_CLOSE();

	/**
	 * @brief 보유 중인 클라이언트 및 리슨 소켓 스마트 포인터 참조를 해제하고 객체를 소멸합니다.
	 */
	virtual ~MSG_PLAYER_CLOSE();

	GSCLIENT_PTR			pClient;
	GSCLIENT_PTR			pListen;

	/**
	 * @brief 대상 클라이언트가 소속된 서버의 Disconnect 메서드를 호출하여 연결 종료를 처리합니다.
	 *
	 * @param Param 실행 컨텍스트 인자(구현에서 사용하지 않음).
	 * @note pClient가 NULL인 경우 시스템 로그에 경고 메시지를 기록합니다.
	 */
	void Execute(LPVOID Param);

	/**
	 * @brief 메시지 실행 취소 인터페이스 구현입니다.
	 *
	 * @note 현재 구현에서는 아무 동작도 수행하지 않습니다.
	 */
	void Undo(){}
};

typedef boost::shared_ptr<MSG_PLAYER_CLOSE> MSG_PLAYER_CLOSE_PTR;
}
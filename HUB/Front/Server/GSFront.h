#pragma once

#include "GSServer.h"
#include "GSArgument.h"
#include "../Ini/INI.h"

/**
 * @brief 클라이언트와 HUB 서버 사이에서 패킷을 중계하는 Front 네트워크 서버 클래스입니다.
 *
 * @note GSNetwork::GSServer::GSServer를 상속하며 싱글톤 매크로 SERVER로 전역 접근합니다.
 */
class GSFront : public GSNetwork::GSServer::GSServer
{
public:
	/**
	 * @brief GSFront 인스턴스를 생성합니다.
	 */
	GSFront(void);

	/**
	 * @brief GSFront 인스턴스를 소멸합니다.
	 */
	~GSFront(void);

	/**
	 * @brief Front.ini 설정을 불러오고 TCP 바인딩, 스레드 풀, IOCP 및 UDP 핸들러를 초기화합니다.
	 *
	 * @return 네트워크 서버 시작 및 초기화에 성공하면 TRUE, 설정 오류나 바인딩 실패 시 FALSE를 반환합니다.
	 * @note 릴레이 전용 서버이므로 패킷 압축(m_UseCompress)과 Nagle 알고리즘(m_Naggle)을 비활성화합니다.
	 */
	BOOL Initialize();

	/**
	 * @brief 세션 연결 종료 이벤트를 처리합니다.
	 *
	 * @param object 연결이 종료된 클라이언트 또는 HUB 프록시 세션 객체.
	 * @return 항상 TRUE를 반환합니다.
	 * @note HUB 프록시(SERVER_CLIENT) 종료 시 프록시를 재생성하고 연결된 HUB가 없으면 전체 클라이언트를 종료하며,
	 *       남아 있는 HUB가 있으면 해당 프록시에 고정된 클라이언트만 종료합니다. 일반 클라이언트(CLIENT) 종료 시에는
	 *       연결된 HUB로 CLIENT_LOGOUT_REQ를 전송합니다.
	 */
	BOOL Disconnect(GSCLIENT_PTR object);

	/**
	 * @brief 신규 클라이언트 접속을 수락하고 패킷 핸들러와 HUB 프록시 쌍을 지정합니다.
	 *
	 * @param object 새로 접속한 클라이언트 세션 객체.
	 * @note 핸들러로 FrontProcess를 설정하고, 클라이언트 ID에 대응하는 HUB 프록시 ID를 Pair로 고정합니다.
	 */
	VOID Accept(GSCLIENT_PTR object);

	FrontINI			  m_Ini;
	
};

#define SERVER Singleton<GSFront>::Instance()
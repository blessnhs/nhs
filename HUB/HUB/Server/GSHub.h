#pragma once

#include "GSServer.h"
#include "GSArgument.h"
#include "../Ini/INI.h"

/**
 * @brief Front 프록시 연결을 수락하고 DB·방·워커 스레드를 총괄하는 HUB 메인 서버 클래스입니다.
 */
class GSHub : public GSNetwork::GSServer::GSServer
{
public:
	/**
	 * @brief GSHub 서버 인스턴스를 생성합니다.
	 */
	GSHub(void);

	/**
	 * @brief GSHub 서버 인스턴스를 소멸합니다.
	 */
	~GSHub(void);

	/**
	 * @brief Hub.ini 설정 로드, MongoDB 초기화, 방 목록 복원 및 네트워크·HTTP 워커 기동을 수행합니다.
	 *
	 * @return 초기화 및 네트워크 리스닝 시작에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 */
	BOOL Initialize();

	/**
	 * @brief Front 프록시 세션의 연결이 종료되었을 때 소속 플레이어와 대기 중 로그인을 일괄 정리합니다.
	 *
	 * @param object 연결이 끊어진 Front 프록시 클라이언트 세션 객체.
	 * @return 정리 완료 후 항상 TRUE를 반환합니다.
	 */
	BOOL Disconnect(GSCLIENT_PTR object);

	/**
	 * @brief 새 Front 프록시 연결을 수락하고 패킷 처리 핸들러(HubProcess)를 바인딩합니다.
	 *
	 * @param object 새로 수락된 Front 프록시 클라이언트 세션 객체.
	 */
	VOID Accept(GSCLIENT_PTR object);

	HubINI			  m_Ini;

	/**
	 * @brief DB 워커 큐에 비동기 작업을 등록하여 모든 동시접속자 기록을 초기화합니다.
	 *
	 * @return 비동기 작업 등록 후 항상 TRUE를 반환합니다.
	 */
	BOOL DeleteAllConcurrentUser();
	
};

#define SERVER Singleton<GSHub>::Instance()
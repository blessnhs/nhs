#pragma once

/**
 * @brief Front 서버의 환경 설정 파일(./Front.ini) 값을 보관하는 싱글톤 설정 클래스입니다.
 *
 * @note 전역 매크로 INI를 통해 싱글톤 인스턴스에 접근합니다.
 */
class FrontINI : public Singleton<FrontINI>
{
public:
	/**
	 * @brief FrontINI 인스턴스를 생성합니다.
	 */
	FrontINI(void) {} 

	/**
	 * @brief FrontINI 인스턴스를 소멸합니다.
	 */
	~FrontINI(void) {}

	/**
	 * @brief ./Front.ini의 [SERVER] 섹션에서 서버 포트, 최대 접속자 수, ODBC 및 HUB 연결 설정을 로드합니다.
	 *
	 * @note 설정 키가 없으면 기본값을 적용하며, 로드된 주요 설정값을 표준 출력으로 출력합니다.
	 */
	VOID Load();

	CHAR Default_FrontIp[MAX_IP_ADDRESS];
	WORD  Default_FrontPort;

	DWORD Port ; 
	DWORD MaxUser ;

	CHAR ODBC_NAME[MAX_CHAR_LENGTH];
	CHAR ODBC_ID[MAX_CHAR_LENGTH];
	CHAR ODBC_PWD[MAX_CHAR_LENGTH];

	INT AliveSeconds;

	float Version;

	CHAR HubIp[MAX_IP_ADDRESS];
	WORD  HubPort;
	WORD  HubSessionCount;

};

#define  INI Singleton<FrontINI>::Instance()

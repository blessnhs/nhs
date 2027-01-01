#pragma once

/**
 * @brief Hub.ini 파일에서 서버 포트, 최대 접속자, 버전, Front 및 DB 접속 설정을 읽어 보관하는 싱글톤 클래스입니다.
 */
class HubINI : public Singleton<HubINI>
{
public:
	/**
	 * @brief HubINI 인스턴스를 생성합니다.
	 */
	HubINI(void) {} 

	/**
	 * @brief HubINI 인스턴스를 소멸합니다.
	 */
	~HubINI(void) {}

	/**
	 * @brief ./Hub.ini의 [SERVER] 섹션에서 서버 및 DB 설정 값을 읽어 멤버 변수에 로드합니다.
	 */
	VOID Load();

	CHAR Default_FrontIp[MAX_IP_ADDRESS];
	WORD  Default_FrontPort;

	DWORD Port ; 
	DWORD MaxUser ;

	DWORD DefaultChannel;	// CHANNEL_ENTER_REQ 를 보내지 않는 구버전 앱이 들어갈 채널 (CHANNEL.proto 의 CHANNEL_ID)

	CHAR SafeGoogleClientId[MAX_CHAR_LENGTH];	// SAFE 채널 로그인에 허용할 구글 웹 클라이언트 ID

	CHAR ODBC_NAME[MAX_CHAR_LENGTH];
	CHAR ODBC_ID[MAX_CHAR_LENGTH];
	CHAR ODBC_PWD[MAX_CHAR_LENGTH];

	CHAR MONGO_URI[MAX_CHAR_LENGTH];
	CHAR MONGO_DB[MAX_CHAR_LENGTH];

	INT AliveSeconds;

	float Version;

};

#define  INI Singleton<HubINI>::Instance()

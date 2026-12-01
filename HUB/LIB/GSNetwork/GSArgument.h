#pragma once

/**
 * @brief 리스닝 포트, 작업 스레드 수, 접속 한도 등 네트워크 서버의 시작 설정을 보관합니다.
 */
class GSArgument
{
public:
	/**
	 * @brief 서버 인수의 기본값을 설정합니다.
	 *
	 * @note 최대 클라이언트 수(1000), 기본 TCP 포트(8245), 로직 스레드 수(8), Alive 체크 시간(10000ms) 등을 초기화합니다.
	 */
	GSArgument(void);

	/**
	 * @brief 서버 인수 객체를 소멸합니다.
	 */
	~GSArgument(void);

	//최대 접속 가능 클라이언트
	WORD m_MaxClient;	
	
	//tcp 바인드 포트
	WORD m_BindPort;

	/**
	 * @brief TCP 리스너 하나가 바인딩할 IPv4 주소와 포트 정보입니다.
	 */
	struct TcpBindEndpoint
	{
		std::string Address;
		WORD Port;
	};

	/**
	 * @brief INI 파일의 SERVER 섹션에서 번호가 붙은 TCP 바인딩 엔드포인트 목록을 읽습니다.
	 *
	 * @param iniPath 읽을 INI 설정 파일의 경로.
	 * @return 모든 항목의 파싱과 검증에 성공하면 true, 형식 오류·범위 초과·잘못된 IPv4 주소 또는 TCP_BIND_COUNT가 m_MaxClient를 초과하면 false를 반환합니다.
	 * @note TCP_BIND_COUNT와 1 기반 TCP_BIND_IP_N(기본값 "0.0.0.0"), TCP_BIND_PORT_N(1~65535)을 읽으며, 전체 검증이 성공한 경우에만 m_TcpBindEndpoints를 교체합니다.
	 */
	bool LoadTcpBindEndpoints(const char* iniPath);

	// An empty list uses the legacy wildcard address and m_BindPort.
	std::vector<TcpBindEndpoint> m_TcpBindEndpoints;

	//로직 쓰레드 카운트
	WORD m_LogicThreadCnt;

	//버전
	WORD m_Version;

	//나글 알고리즘
	BOOL m_Naggle;

	//얼라이브 타임 설정 second 
	DWORD m_AliveTime;

	//압축해제 사용하지 않음 릴레이 서버만 false
	BOOL m_UseCompress = true;

	//udp바인트 포트
	std::vector<DWORD> m_UdpPorts;

	//최대 db thread Count
	WORD m_DBThreadCnt;
};


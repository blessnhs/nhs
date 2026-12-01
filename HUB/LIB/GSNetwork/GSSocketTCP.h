#pragma once

namespace GSNetwork	{ namespace GSSocket	{	namespace GSSocketTCP	{

/**
 * @brief TCP 연결의 소켓 생성, IOCP 비동기 수신 등록, 수신 데이터 복사 및 송신을 담당합니다.
 */
class GSSocketTCP : public GSSocket
{
public:
	/**
	 * @brief TCP 소켓 객체를 생성합니다.
	 */
	GSSocketTCP(void);

	/**
	 * @brief TCP 소켓 객체를 소멸합니다.
	 */
	virtual ~GSSocketTCP(void);

	/**
	 * @brief TCP 소켓의 공통 상태를 초기화합니다.
	 *
	 * @return 항상 TRUE를 반환합니다.
	 */
	BOOL Initialize(VOID);

	/**
	 * @brief 기반 소켓의 종료 처리를 호출하여 TCP 소켓 핸들을 닫습니다.
	 *
	 * @return 열려 있던 소켓을 닫았으면 TRUE, 이미 닫혀 있었으면 FALSE를 반환합니다.
	 */
	BOOL Termination(VOID);
	
	/**
	 * @brief 완료된 TCP 수신 데이터를 패킷 조립 버퍼의 남은 데이터 뒤로 복사합니다.
	 *
	 * @param PacketBuffer 수신 바이트를 이어 붙일 패킷 조립 버퍼.
	 * @param DataLength 이번 IOCP 완료에서 수신한 바이트 길이.
	 * @param RemainLength 조립 버퍼에 이미 쌓여 있는 바이트 길이.
	 * @param MaxPacketBufferSize 조립 버퍼의 전체 크기(바이트).
	 * @return 복사에 성공하면 TRUE(1), 소켓·버퍼·길이가 유효하지 않거나 RemainLength + DataLength가 버퍼 크기 이상이면 FALSE(0)를 반환합니다.
	 * @note 소켓당 미완료 WSARecv가 1개뿐인 전제하에 소켓 락 없이 m_ReceiveBuffer를 복사합니다.
	 */
	int  ReadForIocp(BYTE * PacketBuffer, DWORD DataLength,DWORD RemainLength, DWORD MaxPacketBufferSize);

	/**
	 * @brief WSAEventSelect 경로에서 WSARecv로 TCP 데이터를 읽고 읽은 바이트 수를 전달합니다.
	 *
	 * @param Data 읽은 바이트를 복사받을 출력 버퍼.
	 * @param DataLength 실제로 읽은 바이트 길이를 저장할 출력 참조.
	 * @return 수신 호출이 성공하거나 WSA_IO_PENDING·WSAEWOULDBLOCK이면 TRUE, 그 외 오류 시 소켓을 종료하고 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL ReadForEventSelect(BYTE *Data, DWORD &DataLength);

	/**
	 * @brief 호출자가 제공한 TCP 송신 데이터를 소유 버퍼로 복사해 공통 송신 경로에 제출합니다.
	 *
	 * @param Data 전송할 원본 바이트 버퍼.
	 * @param DataLength 전송할 바이트 길이 (1 이상).
	 * @return 송신 제출에 성공하면 TRUE, 인자가 유효하지 않거나 송신 실패 시 FALSE를 반환합니다.
	 */
	BOOL Write(BYTE *Data, DWORD DataLength);

	/**
	 * @brief 레거시 WRITE_PACKET_INFO 객체의 TCP 송신 데이터를 공통 송신 경로에 제출합니다.
	 *
	 * @param Packet 전송할 데이터와 길이를 담은 WRITE_PACKET_INFO 공유 포인터.
	 * @return 송신 제출에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 */
	BOOL Write(boost::shared_ptr<WRITE_PACKET_INFO> Packet);


	/**
	 * @brief 중첩 I/O(WSA_FLAG_OVERLAPPED)를 지원하는 IPv4 TCP 소켓을 생성합니다.
	 *
	 * @return 소켓 생성에 성공하면 TRUE, 이미 소켓이 존재하거나 생성 실패 시 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL CreateTcpSocket(VOID);

	/**
	 * @brief TCP 소켓에 다음 비동기 WSARecv를 등록하고 미완료 수신 카운트를 증가시킵니다.
	 *
	 * @return WSARecv 등록(즉시 완료 또는 WSA_IO_PENDING)에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락 아래에서 실행되며 등록 실패 시 카운트를 되돌리고 컨텍스트를 해제한 뒤 Termination()을 호출합니다.
	 */
	BOOL InitializeReadForIocp(VOID);

	/**
	 * @brief 연결된 원격 TCP 피어의 IPv4 주소 문자열과 포트를 조회합니다.
	 *
	 * @param szAddr 원격 IPv4 주소 문자열을 기록할 출력 버퍼 (최소 INET_ADDRSTRLEN 크기, NULL이면 기록 생략).
	 * @param usPort 원격 포트 번호를 저장할 출력 참조.
	 * @return getpeername() 조회에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 */
	BOOL GetPeerInfo(LPSTR szAddr, unsigned short &usPort);

	/**
	 * @brief TCP 소켓의 연결 상태 플래그를 원자적으로 설정합니다.
	 *
	 * @param bConnected 설정할 연결 상태 (TRUE: 연결됨, FALSE: 연결 끊김).
	 * @note InterlockedExchange를 사용해 스레드 안전하게 갱신합니다.
	 */
	VOID SetConnected(BOOL bConnected);

	/**
	 * @brief TCP 소켓의 현재 연결 상태 플래그를 원자적으로 읽습니다.
	 *
	 * @return 연결 상태이면 TRUE, 아니면 FALSE를 반환합니다.
	 */
	BOOL GetConnected(VOID);

protected:
	/**
	 * @brief 소유권을 넘겨받은 TCP 송신 버퍼를 소켓 락 아래에서 공통 송신 경로에 등록합니다.
	 *
	 * @param data 송신할 바이트 배열의 소유권 포인터.
	 * @param length 송신할 바이트 길이.
	 * @return SubmitWrite() 제출에 성공하면 TRUE, 실패하면 Termination()을 호출하고 FALSE를 반환합니다.
	 */
	BOOL WriteOwned(std::unique_ptr<BYTE[]> data, DWORD length);
};

}	}	}
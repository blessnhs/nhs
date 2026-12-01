#pragma once

#include <condition_variable>
#include <mutex>


namespace GSNetwork	{ namespace GSSocket	{	namespace GSSocketUDP	{

/**
 * @brief UDP 소켓 바인딩, 비동기 데이터그램 수신·송신 및 포트별 I/O 진단 통계를 관리합니다.
 */
class GSSocketUDP :	public GSSocket
{
public:
	/**
	 * @brief UDP 소켓 객체를 생성하고 원격 주소 저장소를 0으로 초기화합니다.
	 */
	GSSocketUDP(void);

	/**
	 * @brief UDP 소켓 객체를 소멸합니다.
	 */
	~GSSocketUDP(void);

	/**
	 * @brief 기반 소켓과 레거시 신뢰형 UDP 이벤트·스레드 상태를 초기화합니다.
	 *
	 * @return 항상 TRUE를 반환합니다.
	 */
	BOOL Initialize(VOID);

	/**
	 * @brief 소켓과 레거시 UDP 스레드·이벤트 핸들을 정리하고 신뢰형 송신 큐를 비웁니다.
	 *
	 * @return 항상 TRUE를 반환합니다.
	 */
	BOOL Termination(VOID);

	/**
	 * @brief 중첩 I/O를 지원하는 UDP 소켓을 생성하고 지정한 로컬 포트에 바인딩합니다.
	 *
	 * @param port INADDR_ANY에 바인딩할 로컬 UDP 포트 번호.
	 * @return 소켓 생성, 바인딩 및 내부 이벤트 생성에 성공하면 TRUE, 이미 소켓이 있거나 실패 시 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 동작하며 실패 시 Termination()으로 자원을 정리합니다.
	 */
	BOOL CreateUdpSocket(USHORT port);

	/**
	 * @brief 공용 수신 버퍼(m_ReceiveBuffer)에 다음 비동기 WSARecvFrom을 등록합니다.
	 *
	 * @return WSARecvFrom 등록(즉시 완료 또는 WSA_IO_PENDING)에 성공하면 TRUE, 소켓이 없거나 메모리 할당·등록 실패 시 FALSE를 반환합니다.
	 * @note 공용 수신 버퍼를 덮어쓰므로 이전 완료 데이터그램의 파싱을 마친 뒤 호출해야 합니다. 소켓 락 아래에서 실행됩니다.
	 */
	BOOL InitializeReadFromForIocp(VOID);

	/**
	 * @brief IOCP UDP 수신 완료 한 건을 집계하고 미완료 수신이 0이 되면 종료 대기자를 깨웁니다.
	 */
	void CompleteIocpRead();

	/**
	 * @brief 소켓에 걸려 있는 모든 미완료 UDP IOCP 수신이 완료될 때까지 대기합니다.
	 *
	 * @note 소켓을 닫은 뒤 IOCP 워커 스레드 밖에서 호출해야 교착 상태를 피할 수 있습니다.
	 */
	void WaitForIocpReads();

	/**
	 * @brief 바인딩 포트 단위의 수신, 재등록, 오류, 송신 대기 및 핸들러 지연 통계를 시스템 로그에 기록합니다.
	 */
	void LogReceiveStats();

	/**
	 * @brief 이전에 수신이 등록된 포트에서 미완료 수신이 0건으로 끊겨 있으면 수신 재등록을 시도합니다.
	 *
	 * @note 소켓 락(CThreadSync) 아래에서 재확인한 뒤 InitializeReadFromForIocp()를 호출하고 성공 시 재시작 카운터를 증가시킵니다.
	 */
	void TryRestoreIocpRead();

	/**
	 * @brief UDP 패킷 핸들러의 소요 시간을 통계에 반영합니다.
	 *
	 * @param durationMs 패킷 핸들러 실행 소요 시간(밀리초).
	 * @note 5ms 이상 소요된 호출 횟수와 최대 소요 시간(m_MaxHandlerMs)을 원자적으로 갱신합니다.
	 */
	void RecordHandlerTime(ULONGLONG durationMs);
	std::atomic<unsigned long long> InvalidDatagrams{0};
	std::atomic<unsigned long long> ReceiveErrors{0};

	/**
	 * @brief IOCP 완료 수신 버퍼의 데이터그램과 송신자 원격 주소를 호출자에게 전달합니다.
	 *
	 * @param remoteAddress 송신자 IPv4 주소 문자열(스레드 로컬 정적 버퍼)을 가리킬 출력 포인터 참조.
	 * @param remotePort 송신자 UDP 포트 번호를 저장할 출력 참조.
	 * @param data 수신 데이터를 복사받을 호출자 버퍼.
	 * @param dataLength 복사할 데이터그램 바이트 길이 (1 이상 MAX_BUFFER_LENGTH 이하).
	 * @return 복사와 원격 주소 변환에 성공하면 TRUE, 소켓이나 인자가 유효하지 않으면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL ReadFromForIocp(LPSTR& remoteAddress, USHORT &remotePort, BYTE *data, DWORD &dataLength);

	/**
	 * @brief WSAEventSelect 경로에서 데이터그램 한 건을 수신하고 레거시 ACK(9999)를 처리합니다.
	 *
	 * @param remoteAddress 송신자 IPv4 주소 문자열을 기록할 호출자 버퍼 (최소 INET_ADDRSTRLEN 크기).
	 * @param remotePort 송신자 UDP 포트 번호를 저장할 출력 참조.
	 * @param data 수신 데이터를 저장할 호출자 버퍼 (최소 MAX_BUFFER_LENGTH 크기).
	 * @param dataLength 실제 수신한 바이트 길이를 저장할 출력 참조.
	 * @return 일반 데이터그램을 수신했으면 TRUE, 수신 실패이거나 ACK 패킷이면 FALSE를 반환합니다.
	 * @note 소켓 락 아래에서 실행되며 일반 데이터그램 수신 시 송신자에게 2바이트 ACK(9999)를 회신합니다.
	 */
	BOOL ReadFromForEventSelect(LPSTR remoteAddress, USHORT &remotePort, BYTE *data, DWORD &dataLength);

	/**
	 * @brief 레거시 신뢰형 UDP 송신 큐에 데이터를 추가합니다.
	 *
	 * @param remoteAddress 대상 원격 IPv4 주소 문자열.
	 * @param remotePort 대상 원격 UDP 포트 번호 (1 이상).
	 * @param data 전송할 데이터 버퍼.
	 * @param dataLength 전송할 바이트 길이 (1 이상).
	 * @return 큐 적재에 성공하면 TRUE, 소켓이나 인자가 유효하지 않으면 FALSE를 반환합니다.
	 * @note 레거시 경로이며 정상적인 서버 송신에는 WriteTo2()를 사용해야 합니다. 소켓 락 아래에서 동작합니다.
	 */
	BOOL WriteTo(LPCSTR remoteAddress, USHORT remotePort, BYTE *data, DWORD dataLength);

	/**
	 * @brief 지정한 원격 IPv4 주소와 포트로 보낼 데이터를 소유 버퍼에 복사하고 공통 송신 경로에 제출합니다.
	 *
	 * @param remoteAddress 대상 원격 IPv4 주소 문자열.
	 * @param remotePort 대상 원격 UDP 포트 번호 (1 이상).
	 * @param data 전송할 데이터 버퍼.
	 * @param dataLength 전송할 바이트 길이 (1 이상).
	 * @return 송신 제출에 성공하면 TRUE, 인자가 유효하지 않거나 SubmitWrite() 실패 시 FALSE를 반환합니다.
	 */
	BOOL WriteTo2(LPSTR remoteAddress, USHORT remotePort, BYTE *data, DWORD dataLength);

	/**
	 * @brief AcceptEx 형식의 수신 버퍼에서 원격 IPv4 주소와 포트를 추출하는 레거시 보조 함수입니다.
	 *
	 * @param remoteAddress 추출한 원격 IPv4 주소 문자열을 기록할 출력 버퍼 (최소 INET_ADDRSTRLEN 크기).
	 * @param remotePort 추출한 원격 포트 번호를 저장할 출력 참조.
	 * @return 주소 추출에 성공하면 TRUE, remoteAddress가 NULL이면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL GetRemoteAddressAfterAccept(LPTSTR remoteAddress, USHORT &remotePort);
	
	/**
	 * @brief 레거시 신뢰형 UDP 송신 큐의 전송 및 10ms 타임아웃 재시도 루프를 실행하는 스레드 콜백입니다.
	 */
	VOID ReliableUdpThreadCallback(VOID);

	SOCKADDR_IN		m_UdpRemoteInfo;

private:
	std::mutex m_ReceiveCompletionLock;
	std::condition_variable m_ReceivesDrained;
	std::atomic<USHORT> m_BoundPort{0};
	std::atomic<unsigned long long> m_ReadPosted{0};
	std::atomic<unsigned long long> m_ReadCompleted{0};
	std::atomic<unsigned long long> m_ReadPostFailed{0};
	std::atomic<ULONGLONG> m_LastReadCompleted{0};
	std::atomic<unsigned long long> m_ReadRestarts{0};
	std::atomic<unsigned long long> m_HandlersOver5Ms{0};
	std::atomic<ULONGLONG> m_MaxHandlerMs{0};
	
	HANDLE			m_ReliableUdpThreadHandle = nullptr;
	HANDLE			m_ReliableUdpThreadStartupEvent = nullptr;
	HANDLE			m_ReliableUdpThreadDestroyEvent = nullptr;
	HANDLE			m_ReliableUdpThreadWakeUpEvent = nullptr;
	HANDLE			m_ReliableUdpWriteCompleteEvent = nullptr;

	std::queue<std::shared_ptr<WRITE_PACKET_INFO>>		m_ReliableWriteQueue;					
	BOOL			m_IsReliableUdpSending;
	
	/**
	 * @brief 레거시 신뢰형 UDP의 송신 완료 이벤트(m_ReliableUdpWriteCompleteEvent)를 시그널합니다.
	 */
	inline VOID		SetUdpWriteCompleteEvent(VOID);
};

}	}	}

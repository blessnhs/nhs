#pragma once

#include "GSSocketBase.h"
#include "Lock.h"

namespace GSNetwork { namespace GSIocp { class GSIocp; } }

namespace GSNetwork	{ namespace GSSocket	{

// Socket Status
#define STATUS_DISCONNECTED		0x00
#define STATUS_CONNECTED		0x01
#define STATUS_LISTENED			0x02

/**
 * @brief Winsock 핸들과 소켓별 잠금, IOCP 연결 및 공통 송신 경로를 관리하는 기반 소켓 클래스입니다.
 */
class GSSocket
{
private:
	CGSLock m_SocketLock;
	GSNetwork::GSIocp::GSIocp* m_Iocp = nullptr;

protected:
	/**
	 * @brief 송신 버퍼의 소유권을 받아 IOCP 또는 이벤트 기반 송신 경로로 제출합니다.
	 *
	 * @param data 송신할 바이트 배열의 소유권 포인터.
	 * @param length 송신할 바이트 길이 (1 이상).
	 * @param address UDP 송신 시 원격 대상 주소 포인터. TCP 송신이면 nullptr (기본값: nullptr).
	 * @return IOCP 송신 제출 또는 동기 이벤트 기반 송신 완료에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 동작합니다. IOCP가 등록되어 있으면 m_Iocp->SubmitWrite()로 위임하고, 아니면 WSAEvent로 완료까지 대기합니다.
	 */
	BOOL SubmitWrite(std::unique_ptr<BYTE[]> data, DWORD length, const SOCKADDR_IN* address = nullptr);

	/**
	 * @brief 소켓의 CriticalSection을 스코프 수명 동안 보유하는 RAII 잠금 가드입니다.
	 */
	class CThreadSync
	{
	public:
		/**
		 * @brief 대상 소켓의 CriticalSection 잠금을 획득합니다.
		 *
		 * @param owner 잠금을 획득할 대상 GSSocket 인스턴스.
		 */
		explicit CThreadSync(GSSocket& owner) : m_Lock(owner.m_SocketLock)
		{
			m_Lock.Enter();
		}

		/**
		 * @brief 획득한 소켓 CriticalSection 잠금을 해제합니다.
		 */
		~CThreadSync()
		{
			m_Lock.Leave();
		}

		CThreadSync(const CThreadSync&) = delete;
		CThreadSync& operator=(const CThreadSync&) = delete;

	private:
		CGSLock& m_Lock;
	};

public:
	GSSocket(const GSSocket&) = delete;
	GSSocket& operator=(const GSSocket&) = delete;

	/**
	 * @brief 소켓 핸들, 수신 버퍼, 클라이언트 ID 및 미완료 I/O 카운터를 초기 상태로 설정합니다.
	 */
	GSSocket(VOID);

	/**
	 * @brief 기반 소켓 객체를 소멸합니다.
	 */
	virtual ~GSSocket(VOID);

public:

	std::atomic<int>		m_OLP_REMAIN_COUNT_ACC;
	std::atomic<int>		m_OLP_REMAIN_COUNT_REC;
	std::atomic<int>		m_OLP_REMAIN_COUNT_SND;
		
	int				m_ClientId;

protected:
	
					//wsarecvieve에서 이번에 전송받은 패킷 버퍼
	BYTE			m_ReceiveBuffer[MAX_BUFFER_LENGTH];

	SOCKET			m_Socket;

	BOOL			m_bConnected;

public:
	/**
	 * @brief 수신 버퍼와 소켓 기본 상태를 초기화합니다.
	 *
	 * @return 소켓이 미생성 상태여서 초기화에 성공하면 TRUE, 이미 소켓 핸들이 존재하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL			Initialize(VOID);

	/**
	 * @brief 소켓 락 아래에서 소켓 핸들을 닫고 IOCP 참조를 해제합니다.
	 *
	 * @return 열려 있던 소켓 핸들을 닫았으면 TRUE, 이미 비어 있었으면 FALSE를 반환합니다.
	 */
	BOOL			Termination(VOID);

	// [FIX3] 2026-11-27 소켓 락 아래에서 소켓만 닫는다 (closesocket + m_Socket = NULL).
	// 외부에서 GetSocket()으로 핸들을 꺼내 closesocket 하면 안 된다:
	// 닫힌 핸들 값을 OS가 새 소켓에 다시 배정하면, 아직 그 값을 들고 있는 다른 스레드가
	// 엉뚱한 연결로 송수신하게 된다. 이 함수는 송수신 경로와 같은 소켓 락을 잡고 닫으므로 안전하다.
	// GSPacketTCP::Termination과 달리 수신 버퍼 등 패킷 상태는 건드리지 않는다
	// (다른 워커가 같은 연결의 수신을 처리 중이어도 충돌하지 않음).
	/**
	 * @brief 파생 클래스의 패킷 버퍼 상태를 유지한 채 소켓 락 아래에서 핸들만 닫습니다.
	 *
	 * @return 열려 있던 소켓을 닫았으면 TRUE, 이미 닫혀 있었으면 FALSE를 반환합니다.
	 */
	BOOL			CloseSocket(VOID) { return GSSocket::Termination(); }

	/**
	 * @brief 와일드카드 주소("0.0.0.0")와 지정 포트에 TCP 소켓을 바인딩하고 수신 대기를 시작합니다.
	 *
	 * @param port 바인딩할 로컬 TCP 포트 번호 (1 이상).
	 * @param backLog 수신 대기 연결 큐 크기 (1 이상).
	 * @return 바인딩과 리슨 시작에 성공하면 TRUE, 실패하면 소켓을 종료하고 Winsock 오류 코드를 유지한 채 FALSE를 반환합니다.
	 */
	BOOL			Listen(USHORT port, INT backLog);

	/**
	 * @brief 지정한 IPv4 주소와 TCP 포트에 소켓을 바인딩하고 접속 대기를 시작합니다.
	 *
	 * @param address 바인딩할 IPv4 주소 문자열 (예: "0.0.0.0").
	 * @param port 바인딩할 로컬 TCP 포트 번호 (1 이상).
	 * @param backLog 수신 대기 연결 큐 크기 (1 이상).
	 * @return SO_EXCLUSIVEADDRUSE, bind, listen 및 SO_LINGER(1, 0) 설정에 모두 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 동작하며 인자가 유효하지 않으면 WSAEINVAL을 설정합니다.
	 */
	BOOL Listen(const char* address, USHORT port, INT backLog);

	/**
	 * @brief 새 중첩 TCP 소켓을 생성하고 리스닝 소켓에 대해 AcceptEx를 등록합니다.
	 *
	 * @param listenSocket 접속을 수락할 리스닝 소켓 핸들.
	 * @return 소켓 생성과 AcceptEx 등록(또는 ERROR_IO_PENDING)에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락 아래에서 동작하며 m_Socket이 이미 있으면 실패합니다. 등록 실패 시 I/O 카운트와 컨텍스트를 롤백하고 Termination()을 호출합니다.
	 */
	BOOL			Accept(SOCKET listenSocket);

	/**
	 * @brief 기존 소켓 핸들을 재사용하여 리스닝 소켓에 대해 AcceptEx를 등록하는 대체 경로입니다.
	 *
	 * @param listenSocket 접속을 수락할 리스닝 소켓 핸들.
	 * @return AcceptEx 등록(또는 ERROR_IO_PENDING)에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락 아래에서 동작하며 실패 시 I/O 카운트와 컨텍스트를 롤백하고 Termination()을 호출합니다.
	 */
	BOOL			Accept2(SOCKET listenSocket);

	/**
	 * @brief 소켓에 TCP keep-alive 옵션을 설정합니다.
	 *
	 * @param socket_id 옵션을 적용할 대상 소켓 핸들.
	 * @param keep_alive 레거시 keep-alive 활성화 인자 (기본값: 40, 현재 구현에서는 고정값 사용).
	 * @param keep_idle 레거시 유휴 대기 시간 인자 (기본값: 600, 현재 구현에서는 5000ms 고정 사용).
	 * @param keep_count 레거시 프로브 횟수 인자 (기본값: 10, 현재 구현에서 미사용).
	 * @param keep_intvl 레거시 프로브 간격 인자 (기본값: 8, 현재 구현에서는 1000ms 고정 사용).
	 * @return 항상 TRUE를 반환합니다.
	 * @note WSAIoctl(SIO_KEEPALIVE_VALS)로 keepalivetime=5000ms, keepaliveinterval=1000ms를 설정합니다.
	 */
	BOOL			SetSocketOption(SOCKET socket_id,int keep_alive = 40, int keep_idle = 600, int keep_count  = 10, int keep_intvl = 8);


	/**
	 * @brief AcceptEx 수신 버퍼에서 주소 정보를 추출해 문자열과 포트로 반환합니다.
	 *
	 * @param ipaddress 추출한 IPv4 주소 문자열을 저장할 출력 참조.
	 * @param port 추출한 포트 번호를 저장할 출력 참조.
	 * @return 현재 구현은 주소와 포트를 기록한 뒤에도 항상 FALSE를 반환합니다.
	 * @note 함수명과 달리 GetAcceptExSockaddrs가 반환하는 원격(Remote) 주소와 포트를 추출하며 소켓 락 아래에서 실행됩니다.
	 */
	BOOL			GetLocalIP(std::string& ipaddress,int &port);

	/**
	 * @brief 소켓에 바인딩된 로컬 TCP/UDP 포트 번호를 조회합니다.
	 *
	 * @return 호스트 바이트 순서의 로컬 포트 번호. 소켓이 없거나 getsockname() 실패 시 0을 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	USHORT			GetLocalPort(VOID);
	
	/**
	 * @brief 생성된 소켓으로 지정 IPv4 주소와 포트에 TCP 연결을 시도합니다.
	 *
	 * @param address 접속할 원격 IPv4 주소 문자열.
	 * @param port 접속할 원격 TCP 포트 번호 (1 이상).
	 * @return WSAConnect가 성공하거나 WSAEWOULDBLOCK이면 TRUE, 실패하면 소켓을 종료하고 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL			Connect(LPSTR address, USHORT port);

	/**
	 * @brief 필요 시 TCP 소켓을 생성하고 원격 IPv4 주소 또는 호스트명으로 연결합니다.
	 *
	 * @param address 접속할 원격 IPv4 주소 또는 도메인 호스트명 문자열.
	 * @param port 접속할 원격 TCP 포트 번호.
	 * @return 연결에 성공한 소켓 핸들. 주소 해석·옵션 설정·WSAConnect 실패 시 0을 반환합니다.
	 * @note 소켓 락 아래에서 동작하며 inet_pton 실패 시 getaddrinfo로 IPv4를 해석하고 SO_LINGER(1, 0)과 SO_KEEPALIVE를 설정합니다.
	 */
	SOCKET			Connect2(LPSTR address, USHORT port);

	/**
	 * @brief 현재 소켓 핸들 값을 스레드 안전하게 조회합니다.
	 *
	 * @return 현재 Winsock 핸들. 닫혀 있으면 NULL(0)을 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 읽습니다.
	 */
	SOCKET			GetSocket(VOID);

	/**
	 * @brief 소켓을 지정한 IOCP 완료 포트에 연결하고 송신에 사용할 IOCP 참조를 저장합니다.
	 *
	 * @param iocp 소켓을 등록할 GSIocp 인스턴스.
	 * @param completionKey IOCP 완료 통지에 사용할 완료 키.
	 * @return 완료 포트 등록에 성공하면 TRUE, 소켓이 없거나 등록 실패 시 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL RegisterIocp(GSNetwork::GSIocp::GSIocp& iocp, ULONG_PTR completionKey);

	// [FIX4] 2026-11-27 AcceptEx로 받은 소켓에 리슨 소켓의 속성을 상속시킨다 (SO_UPDATE_ACCEPT_CONTEXT).
	// 설정하지 않으면 getpeername / getsockname / shutdown / 일부 setsockopt가 실패한다.
	/**
	 * @brief AcceptEx로 수락된 소켓에 리스닝 소켓의 컨텍스트(SO_UPDATE_ACCEPT_CONTEXT)를 적용합니다.
	 *
	 * @param listenSocket 속성을 상속받을 리스닝 소켓 핸들.
	 * @return setsockopt 적용에 성공하면 TRUE, 소켓 핸들이 유효하지 않거나 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL UpdateAcceptContext(SOCKET listenSocket);

	/**
	 * @brief 리스너 소켓 락 아래에서 리스닝 소켓의 Accept 컨텍스트를 현재 소켓에 적용합니다.
	 *
	 * @param listener 속성을 상속받을 리스너 GSSocket 객체.
	 * @return 컨텍스트 적용에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 */
	BOOL UpdateAcceptContext(GSSocket& listener);
	
	/**
	 * @brief 문자열 작업 정보를 포함해 SEH 예외 설명을 구성하는 예외 필터입니다.
	 *
	 * @param pExceptionInfo Windows SEH 예외 포인터 정보.
	 * @param Info 예외 발생 위치를 식별하는 문자열.
	 * @return 항상 EXCEPTION_EXECUTE_HANDLER를 반환합니다.
	 */
	long			ExceptionFilter(LPEXCEPTION_POINTERS pExceptionInfo, char *Info);

	/**
	 * @brief 숫자 작업 식별자를 포함해 SEH 예외 설명을 구성하는 예외 필터입니다.
	 *
	 * @param pExceptionInfo Windows SEH 예외 포인터 정보.
	 * @param Info 예외 발생 작업을 식별하는 숫자 코드.
	 * @return 항상 EXCEPTION_EXECUTE_HANDLER를 반환합니다.
	 */
	long			ExceptionFilter(LPEXCEPTION_POINTERS pExceptionInfo, DWORD Info);

	/**
	 * @brief 내부 중첩 수신 버퍼(m_ReceiveBuffer)의 시작 주소를 반환합니다.
	 *
	 * @return 수신 버퍼의 BYTE 포인터.
	 */
	BYTE *GetBuffer();
};

}	}
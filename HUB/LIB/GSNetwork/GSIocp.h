#pragma once

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>

struct _OVERLAPPED_EX;

class GSClient;

namespace GSNetwork	{	namespace GSIocp	{

/**
 * @brief Windows I/O 완료 포트(IOCP)와 워커 스레드를 관리하며 I/O 완료 결과를 파생 서버 콜백으로 전달합니다.
 *
 * @note 송신 제출 및 종료 동기화를 위해 내부적으로 `m_SubmissionLock`(공유/배타 락)과 `m_PendingWritesLock`을 사용합니다.
 */
class GSIocp
{
public:
	/**
	 * @brief 완료 포트 핸들과 워커 스레드 관리에 필요한 멤버 상태를 초기화합니다.
	 */
	GSIocp(void);
	/**
	 * @brief IOCP 기반 객체의 가상 소멸자입니다.
	 */
	virtual ~GSIocp(void);

private:
	HANDLE				m_Handle;
	DWORD				m_WTCnt;

	std::vector<HANDLE>	m_WTVector;

	HANDLE				m_BeginEvtHandle;
	std::shared_timed_mutex m_SubmissionLock;
	bool m_AcceptingWrites = false;
	std::mutex m_PendingWritesLock;
	std::condition_variable m_WritesDrained;
	std::map<OVERLAPPED*, SOCKET> m_PendingWrites;

protected:
	/**
	 * @brief 현재 실행 중인 스레드가 이 완료 포트의 워커 스레드인지 확인합니다.
	 *
	 * @return 현재 스레드가 이 인스턴스의 워커 스레드이면 `true`, 아니면 `false`.
	 * @note 스레드 로컬 포인터(`currentIocpWorker`)와 `this`를 비교하여 판별합니다.
	 */
	bool IsWorkerThread() const;
	/**
	 * @brief 수신 완료 시 전송된 바이트 수를 파생 서버에 전달하는 순수 가상 콜백입니다.
	 *
	 * @param client_id 수신이 완료된 클라이언트 식별자.
	 * @param dataLength 수신 완료된 바이트 수.
	 */
	virtual VOID		OnRead(int client_id, DWORD dataLength)	= 0;
	/**
	 * @brief 송신 완료 시 전송된 바이트 수를 파생 서버에 전달하는 순수 가상 콜백입니다.
	 *
	 * @param client_id 송신이 완료된 클라이언트 식별자.
	 * @param dataLength 송신 완료된 바이트 수.
	 */
	virtual VOID		OnWrote(int client_id, DWORD dataLength)	= 0;
	/**
	 * @brief Accept 완료를 파생 서버에 전달하는 순수 가상 콜백입니다.
	 *
	 * @param client_id 연결이 수락된 클라이언트 식별자.
	 */
	virtual VOID		OnConnected(int client_id)				= 0;
	/**
	 * @brief 대상 클라이언트의 연결 종료 처리를 파생 서버에 요청하는 순수 가상 콜백입니다.
	 *
	 * @param client_id 연결을 종료할 클라이언트 식별자.
	 * @param isForce 강제 종료 여부. 기본값은 `false`입니다.
	 */
	virtual VOID		OnDisconnected(int client_id, bool isForce = false)			= 0;
	/**
	 * @brief 실패한 I/O 완료나 TCP 0바이트 수신(EOF) 시 작업 종류와 클라이언트 ID를 전달하는 순수 가상 콜백입니다.
	 *
	 * @param client_id 오류가 발생했거나 연결이 닫힌 클라이언트 식별자.
	 * @param type 실패 또는 종료가 발생한 I/O 작업 종류(`IO_TYPE`).
	 */
	virtual VOID		OnDisconnected2(int client_id,int type) = 0;

public:
	/**
	 * @brief I/O 완료 포트를 생성하고 프로세서 수의 2배만큼 워커 스레드를 시작합니다.
	 *
	 * @return 완료 포트와 모든 워커 스레드 초기화에 성공하면 `TRUE`, 실패하면 `FALSE`.
	 * @note 워커 스레드 생성 또는 이벤트 생성에 실패하면 내부적으로 `Termination()`을 호출해 정리합니다.
	 */
	BOOL				Initialize(VOID);
	/**
	 * @brief 신규 송신 제출을 차단하고 미완료 송신을 취소·회수한 뒤 모든 워커 스레드와 완료 포트를 종료합니다.
	 *
	 * @return 정상 종료되면 `TRUE`, 이 인스턴스의 워커 스레드 내부에서 호출되면 `FALSE`.
	 * @note `CancelIoEx`로 미완료 송신을 취소한 뒤 모든 송신 완료가 회수될 때까지 대기합니다. 워커 스레드에서 호출하면 교착 방지를 위해 즉시 `FALSE`를 반환합니다.
	 */
	BOOL				Termination(VOID);
	/**
	 * @brief 완료 포트가 현재 추적 중인 미완료 송신 작업의 개수를 반환합니다.
	 *
	 * @return 진행 중인 송신 작업 수.
	 * @note `m_PendingWritesLock`을 획득하여 스레드 안전하게 조회합니다.
	 */
	size_t GetPendingWriteCount();
	
	/**
	 * @brief 소켓을 이 완료 포트에 연결하고 완료 키를 등록합니다.
	 *
	 * @param socket 완료 포트에 연결할 소켓 핸들.
	 * @param completionKey 완료 통지 시 반환될 완료 키 값.
	 * @return 연결에 성공하면 `TRUE`, 송신 비허용 상태이거나 인자가 유효하지 않거나 등록에 실패하면 `FALSE`.
	 * @note `m_SubmissionLock`을 공유 락으로 획득해 종료 절차와 동기화합니다.
	 */
	BOOL				RegIocpHandler(SOCKET socket, ULONG_PTR completionKey);
	/**
	 * @brief 송신 컨텍스트의 소유권을 받아 `WSASend` 또는 `WSASendTo` 비동기 송신을 등록합니다.
	 *
	 * @param socket 데이터를 송신할 대상 소켓 핸들.
	 * @param operation 송신 버퍼 및 대상 주소가 포함된 확장 `OVERLAPPED` 컨텍스트.
	 * @param length 송신할 데이터의 바이트 길이.
	 * @param addressed 대상 주소를 지정하는 `WSASendTo` 사용 여부(`true`이면 UDP 등 주소 지정 송신, `false`이면 `WSASend`).
	 * @return 즉시 완료되거나 `WSA_IO_PENDING`으로 정상 등록되면 `TRUE`, 종료 중이거나 동기 제출에 실패하면 `FALSE`.
	 * @note 등록 전 미완료 송신 맵에 기록하고 소유권을 워커로 이전합니다. 완료 패킷이 생성되지 않는 동기 제출 실패 시 추적 맵에서 제거하고 `operation`을 즉시 해제합니다.
	 */
	BOOL SubmitWrite(SOCKET socket, std::unique_ptr<_OVERLAPPED_EX> operation, DWORD length, bool addressed);

	/**
	 * @brief 완료 포트에서 I/O 완료 패킷을 수신하여 컨텍스트를 회수하고 작업 종류별 콜백을 호출합니다.
	 *
	 * @note `NULL` OVERLAPPED 종료 신호나 포트 핸들 해제 시 루프를 종료합니다. `OnRead`/`OnConnected` 중 C++ 예외가 발생하면 로그를 남기고 해당 연결의 강제 종료를 시도합니다.
	 */
	VOID				WorkerThread(VOID);

private:
	// [FIX2] 워커에서 예외가 났을 때 멈춘 연결 정리
	/**
	 * @brief 워커 스레드에서 `OnRead` 또는 `OnConnected` 처리 중 예외가 발생한 클라이언트의 강제 종료를 시도합니다.
	 *
	 * @param ObjectId 강제 종료할 클라이언트 식별자. 음수이면 아무 작업도 수행하지 않습니다.
	 * @note 정리 도중 발생하는 예외를 내부에서 포착하여 워커 스레드 종료를 방지합니다.
	 */
	VOID				CleanupAfterWorkerException(int ObjectId);

public:
	
	/**
	 * @brief 구조적 예외(SEH) 정보를 진단 문자열로 포맷하는 예외 필터입니다.
	 *
	 * @param pExceptionInfo 발생한 예외의 컨텍스트 및 레코드 정보 포인터.
	 * @param szPosition 예외가 발생한 위치를 나타내는 문자열.
	 * @return 항상 `EXCEPTION_EXECUTE_HANDLER`를 반환합니다.
	 */
	LONG				ExceptionFilter( LPEXCEPTION_POINTERS pExceptionInfo, LPCSTR szPosition );


	// [FIX3] 2026-11-27 사용 금지: 핸들 값만 받아 소켓 락 없이 closesocket 하므로 핸들 재사용 문제가 생긴다.
	// 대신 GSClient::Close() 또는 GSSocket::CloseSocket()을 쓴다. (기존 코드 호환을 위해 함수는 남겨 둠)
	/**
	 * @brief 원시 소켓 핸들을 직접 닫는 레거시 API입니다.
	 *
	 * @param client 닫을 원시 소켓 핸들.
	 * @note 소켓 락 없이 `closesocket`을 호출하므로 핸들 재사용 문제가 발생할 수 있습니다. 대신 `GSClient::Close()` 또는 `GSSocket::CloseSocket()`을 사용하십시오.
	 */
	[[deprecated("Use GSClient::Close() or GSSocket::CloseSocket() instead (closes under the socket lock).")]]
	VOID				Close(SOCKET client);
};

}	}
#pragma once

namespace GSNetwork { namespace GSEventSelect	{

/**
 * @brief `WSAEventSelect` 기반 소켓 네트워크 이벤트를 전용 스레드에서 감시하고 파생 클래스 콜백으로 전달합니다.
 */
class GSEventSelect
{
public:
	/**
	 * @brief 이벤트 핸들, 스레드 핸들, 소켓 멤버를 `NULL`로 초기화합니다.
	 */
	GSEventSelect(void);
	/**
	 * @brief 소켓 이벤트 선택 객체의 가상 소멸자입니다.
	 */
	virtual ~GSEventSelect(void);

private:
	HANDLE			m_SelectEventHandle;
	HANDLE			m_StartupEventHandle;
	HANDLE			m_DestroyEventHandle;

	HANDLE			m_SelectThreadHandle;

	SOCKET			m_Socket;

protected:
	/**
	 * @brief `FD_READ` 이벤트 수신 시 호출되는 파생 클래스의 순수 가상 수신 콜백입니다.
	 */
	virtual VOID	OnIoRead(VOID)			= 0;
	//virtual VOID	OnIoWrote(VOID)			= 0;
	/**
	 * @brief `FD_CONNECT` 이벤트 수신 시 호출되는 파생 클래스의 순수 가상 연결 콜백입니다.
	 */
	virtual VOID	OnIoConnected(VOID)		= 0;
	/**
	 * @brief `FD_CLOSE` 이벤트 수신 시 호출되는 파생 클래스의 순수 가상 연결 종료 콜백입니다.
	 */
	virtual VOID	OnIoDisconnected(VOID)	= 0;

public:
	/**
	 * @brief 지정한 소켓에 네트워크 이벤트(`FD_CONNECT | FD_READ | FD_WRITE | FD_CLOSE`)를 등록하고 감시 스레드를 시작합니다.
	 *
	 * @param socket 이벤트를 감시할 대상 소켓 핸들.
	 * @return 초기화 및 감시 스레드 시작에 성공하면 `TRUE`, 소켓이 유효하지 않거나 이미 초기화되었거나 시스템 호출이 실패하면 `FALSE`.
	 * @note 감시 스레드가 대기 루프에 진입할 때까지 `m_StartupEventHandle`로 동기화하며, 실패 시 `Termination()`을 호출합니다.
	 */
	BOOL			Initialize(SOCKET socket);
	/**
	 * @brief 감시 스레드에 종료 이벤트를 알리고 스레드 종료 대기 후 이벤트 및 스레드 핸들을 닫습니다.
	 *
	 * @return 소켓이 등록되어 있어 정리를 수행했으면 `TRUE`, 등록된 소켓이 없으면 `FALSE`.
	 */
	BOOL			Termination(VOID);

	/**
	 * @brief 종료 이벤트와 소켓 이벤트를 대기하며 발생한 네트워크 이벤트를 대응 콜백으로 전달하는 스레드 루프입니다.
	 *
	 * @note 종료 이벤트 수신, `WSAEnumNetworkEvents` 실패, `FD_CONNECT` 오류 또는 `FD_CLOSE` 처리 시 루프를 종료합니다.
	 */
	VOID			SelectThreadCallback(VOID);
};

}	}	
#pragma once

/**
 * @brief 서버 메인 프로세스에 1초 주기의 시스템 타이머 메시지(MSG_PLAYER_TIME)를 전달하는 시스템 타이머 클래스입니다.
 */
class SysTimer : public GSFrames::GSTimerQ::GSTimerQ  
{
public:
	/**
	 * @brief SysTimer 객체를 생성하고 기본 타이머 큐를 초기화합니다.
	 */
	SysTimer();

	/**
	 * @brief SysTimer 객체를 소멸합니다.
	 */
	~SysTimer();

	/**
	 * @brief 시스템 타이머 작업 식별자 열거형입니다.
	 */
	enum {
		SYS_TIMER  = 1,
	};

	/**
	 * @brief 타이머 작업 만료 시 호출되어 메인 프로세스에 ONTIME 메시지를 등록하고 다음 1초 타이머를 재등록합니다.
	 *
	 * @param Arg 만료된 SysTimerJob 객체 포인터.
	 * @note 콜백 처리 완료 후 전달받은 SysTimerJob 객체를 delete로 해제합니다.
	 */
	static void CALLBACK OnEvt(LPVOID Arg);

	/**
	 * @brief 대상 서버 포인터를 저장하고 최초 시스템 타이머 작업을 등록하여 주기 실행을 시작합니다.
	 *
	 * @param pServer 타이머 이벤트를 전달받을 GSServer 인스턴스 포인터.
	 */
	void Start(LPVOID pServer);

//	boost::object_pool<SysTimerJob>									m_SysTimerJobPool;

	LPVOID pGSServer;
};

/**
 * @brief 전역 정적 SysTimer 싱글턴 인스턴스의 참조를 반환합니다.
 *
 * @return 전역 SysTimer 인스턴스 참조.
 */
extern SysTimer &GetSysTimer();
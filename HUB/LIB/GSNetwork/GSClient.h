#pragma once

#include <boost/enable_shared_from_this.hpp>

#include "GSPacketTCP.h"
#include "GSPacketUDP.h"
#include "IProcess.h"
#include "IResponse.h"
#include "IHandler.h"
#include "./IMessage.h"
#include "IClientSession.h"

using namespace GSNetwork;
//namespace GSNetwork	{	namespace GSClient	{

typedef GSSocket::GSPacket::GSPacketTCP::GSPacketTCP GSPacketTCP;
typedef GSSocket::GSPacket::GSPacketUDP::GSPacketUDP GSPacketUDP;

//패킷 필터링 관련 정보 구조체
/**
 * @brief 패킷 종류별 남용 검사에 쓰이는 시각과 사용 상태를 보관합니다.
 */
struct stPacketContext
{
	DWORD m_dwTime;
	BOOL  m_bUse;
};

/**
 * @brief 로그에 전달할 계정과 인증 이벤트 정보를 보관합니다.
 */
struct _LogContext
{
	WCHAR account[MAX_ID_LENGTH];
	bool IsSendedAuth;
	DWORD Time;
};

/**
 * @brief 클라이언트 세션의 연결 유형을 구분하는 열거형입니다.
 */
enum ClientType
{
	CLIENT,				//일반유저	
	SERVER_CLIENT		// 서버간에 연결
};

/**
 * @brief 클라이언트 생성·소멸과 맵 제거 후 잔존 상태에 대한 전역 집계 구조체입니다.
 */
struct GSClientLifetimeStats
{
	unsigned long long Created;
	unsigned long long Destroyed;
	unsigned long long RemovedFromMap;
	unsigned long long IdsRetiredWithPendingIo;
	int PeakLive;
	int RemovedStillLive;
};

/**
 * @brief TCP 세션 또는 UDP 포트와 연결 상태, 패킷 처리기, 작업 라우팅 정보를 관리합니다.
 */
class GSClient : public GSGuard<GSClient>,public IClientSession::IClientSession ,public IResponse , public IHandler<IMessagePtr>, public boost::enable_shared_from_this<GSClient>
{
public:
	/**
	 * @brief 클라이언트 생성·소멸과 맵 제거 관련 전역 카운터 스냅샷을 읽습니다.
	 *
	 * @return 전역 생명주기 집계 값을 담은 GSClientLifetimeStats 구조체.
	 * @note 각 카운터는 memory_order_relaxed로 독립적으로 로드됩니다.
	 */
	static GSClientLifetimeStats GetLifetimeStats();

	/**
	 * @brief 클라이언트 맵 소유권이 제거된 객체를 소멸 지연 추적 목록에 등록합니다.
	 *
	 * @note 전역 뮤텍스(DetachedClientsLock) 아래에서 이중 연결 리스트에 추가하고 제거·잔존 카운터를 증가시킵니다.
	 */
	void MarkRemovedFromMap();

	/**
	 * @brief 맵 제거 후 30초 넘게 생존해 있는 클라이언트 수와 오래된 객체 샘플을 시스템 로그에 기록합니다.
	 *
	 * @note 최대 지연 완료 시간, 중복 종료 무시 횟수 및 최대 4개의 지연 클라이언트 ID를 함께 출력합니다.
	 */
	static void LogDetachedClients();


	/**
	 * @brief 연결 및 작업 상태를 기본값으로 초기화하고 전역 생성·최대 생존 카운터를 갱신합니다.
	 */
	GSClient(void);

	/**
	 * @brief 소켓을 종료하고 미완료 I/O 진단 기록 및 분리 추적 목록·소멸 카운터를 정리합니다.
	 *
	 * @note TCP 소켓에 미완료 Accept·Read·Write가 남아 있으면 경고 로그와 함께 미완료 은퇴 카운터를 증가시킵니다.
	 */
	~GSClient(void);

	/**
	 * @brief 전송 방식과 클라이언트 유형을 설정하고 해당 패킷 소켓 객체를 생성합니다.
	 *
	 * @param Type 사용할 전송 방식 (TCP 또는 UDP).
	 * @param type 클라이언트 유형 (기본값: CLIENT).
	 * @return TCP 또는 UDP 소켓 생성에 성공하면 TRUE, 지원하지 않는 방식이면 FALSE를 반환합니다.
	 */
	BOOL											Create(BYTE Type,ClientType type = CLIENT);

	/**
	 * @brief 클라이언트가 보관한 연결 상태, DB 스탬프 및 검사 맵을 초기화합니다.
	 *
	 * @note 객체 락(CThreadSync)을 획득한 뒤 m_PairPlayerId를 ULONG_MAX로 재설정하고 각종 상태 필드를 비웁니다.
	 */
	VOID											Clear();

	/**
	 * @brief 현재 전송 방식에 해당하는 소켓 핸들을 반환합니다.
	 *
	 * @return TCP 또는 UDP 소켓의 Winsock 핸들. 유효하지 않은 전송 방식이면 0을 반환합니다.
	 */
	SOCKET											GetSocket(VOID);

	/**
	 * @brief TCP 패킷 소켓의 공유 참조를 반환합니다.
	 *
	 * @return 내부 GSPacketTCP 공유 포인터. TCP로 생성되지 않았으면 빈 포인터를 반환합니다.
	 */
	boost::shared_ptr<GSPacketTCP>					GetTCPSocket();

	/**
	 * @brief UDP 패킷 소켓의 공유 참조를 반환합니다.
	 *
	 * @return 내부 GSPacketUDP 공유 포인터. UDP로 생성되지 않았으면 빈 포인터를 반환합니다.
	 */
	boost::shared_ptr<GSPacketUDP>					GetUDPSocket();

	/**
	 * @brief 현재 전송 방식의 다음 비동기 IOCP 수신을 등록합니다.
	 *
	 * @return 수신 등록에 성공하면 TRUE, 실패하거나 전송 방식이 유효하지 않으면 FALSE를 반환합니다.
	 * @note TCP는 InitializeReadForIocp(), UDP는 InitializeReadFromForIocp()를 호출합니다.
	 */
	BOOL											InitializeReadForIocp(VOID);

	/**
	 * @brief 클라이언트의 연결 상태를 원자적으로 갱신합니다.
	 *
	 * @param bConnected 설정할 연결 상태 (TRUE: 연결됨, FALSE: 연결 끊김).
	 */
	VOID											SetConnected(BOOL bConnected) ;

	/**
	 * @brief 현재 클라이언트의 연결 상태를 읽습니다.
	 *
	 * @return 연결 상태이면 TRUE, 아니면 FALSE를 반환합니다.
	 */
	BOOL											GetConnected(VOID); 

	/**
	 * @brief 현재 전송 방식의 송신 완료 후처리를 호출합니다.
	 *
	 * @return 기반 패킷 소켓의 WriteComplete() 결과. 유효하지 않은 전송 방식이면 FALSE를 반환합니다.
	 */
	BOOL											WriteComplete(VOID);

	/**
	 * @brief 현재 패킷 처리기의 공유 참조를 스레드 안전하게 읽습니다.
	 *
	 * @return 연결된 IProcess<int> 공유 포인터. 미설정 시 빈 포인터를 반환합니다.
	 * @note boost::atomic_load를 사용하여 SetProcess()와의 동시 접근을 보호합니다.
	 */
	boost::shared_ptr<IProcess<int>>				GetProcess();

	/**
	 * @brief 패킷 처리기의 공유 참조를 교체합니다.
	 *
	 * @param Process 이 클라이언트에 연결할 패킷 처리기 공유 포인터.
	 * @note 객체 락(CThreadSync) 아래에서 Process가 null이 아니면 pOwnerId를 먼저 설정한 뒤 boost::atomic_store로 공개합니다.
	 */
	void											SetProcess(boost::shared_ptr<IProcess<int>> Process);

	/**
	 * @brief 템플릿으로 지정한 패킷 처리기 인스턴스를 생성하여 이 클라이언트에 연결합니다.
	 *
	 * @note U 타입 객체를 동적 할당한 뒤 SetProcess()를 통해 등록합니다.
	 */
	template<class U>
	VOID   										    SetHandler()
	{
		
		boost::shared_ptr<U> Handler(new U);
		SetProcess(Handler);
	}

	/**
	 * @brief 응답 콜백의 기본 구현입니다.
	 *
	 * @param Data 응답과 함께 전달된 데이터 포인터.
	 * @note 기본 구현은 아무 작업도 수행하지 않습니다.
	 */
	virtual VOID									OnResponse(LPVOID Data);

	/**
	 * @brief 메시지 이벤트 콜백의 기본 구현입니다.
	 *
	 * @param Arg 전달된 메시지 포인터.
	 * @note 기본 구현은 아무 작업도 수행하지 않습니다.
	 */
	virtual void									OnEvt(IMessagePtr Arg);

	/**
	 * @brief 유휴 연결 점검에 쓰이는 마지막 활동 시각을 설정합니다.
	 *
	 * @param Time 기록할 활동 시각(틱 카운트).
	 * @note memory_order_relaxed로 원자적 저장합니다.
	 */
	void											SetAliveTime(DWORD Time);

	/**
	 * @brief 마지막 활동 시각을 반환합니다.
	 *
	 * @return 마지막으로 기록된 활동 시각(틱 카운트).
	 */
	DWORD											GetAliveTime();

	/**
	 * @brief 진행 중인 DB 작업 카운트를 1 증가시키고 마지막 DB 스탬프 시각을 갱신합니다.
	 */
	void											IncDBStamp();

	/**
	 * @brief 완료된 DB 작업을 반영해 진행 중인 DB 작업 카운트를 1 감소시킵니다.
	 */
	void											DecDBStamp();

	/**
	 * @brief 현재 진행 중인 DB 작업 카운트를 반환합니다.
	 *
	 * @return 미완료 DB 작업 수.
	 */
	DWORD											GetDBStamp();

	/**
	 * @brief 클라이언트의 종료 예정 상태를 설정합니다.
	 *
	 * @param _terminate 종료 예정 여부 (true: 종료 예정).
	 */
	void											SetWillBeTerminated(bool _terminate);

	/**
	 * @brief 클라이언트의 종료 예정 상태를 반환합니다.
	 *
	 * @return 종료 예정이면 TRUE, 아니면 FALSE를 반환합니다.
	 */
	BOOL											GetWillBeTerminated();

	/**
	 * @brief 현재 클라이언트의 패킷 처리 메시지를 로직 스레드 큐에 등록합니다.
	 *
	 * @param client 패킷 처리를 수행할 클라이언트 공유 참조.
	 * @note MSG_PLAYER_PACKET을 할당해 GetMyTP() 대상 스레드로 MAINPROC에 등록합니다.
	 */
	VOID											TakeMsg(boost::shared_ptr<GSClient> client);


	/**
	 * @brief 이름으로 지정한 작업의 완료 상태를 조회합니다.
	 *
	 * @param _str 조회할 작업 이름.
	 * @return 완료 상태로 기록되어 있으면 true, 미등록이거나 미완료이면 false를 반환합니다.
	 * @note 객체 락(CThreadSync)으로 내부 맵 접근을 동기화합니다.
	 */
	bool											GetCompleteJob(const std::wstring _str);

	/**
	 * @brief 이름으로 지정한 작업의 완료 상태를 갱신합니다.
	 *
	 * @param _str 갱신할 작업 이름.
	 * @param Value 설정할 완료 여부.
	 * @note 객체 락(CThreadSync)으로 내부 맵 접근을 동기화합니다.
	 */
	void											SetCompleteJob(const std::wstring _str,bool Value);

	/**
	 * @brief 마지막으로 DB 작업 스탬프가 증가한 시각을 반환합니다.
	 *
	 * @return IncDBStamp() 호출 시 기록된 틱 카운트.
	 */
	DWORD											GetDBStampTime();

public:	

	/**
	 * @brief 송신 이벤트를 처리하는 가상 콜백입니다.
	 *
	 * @param MainId 메인 프로토콜 ID.
	 * @param SubId 서브 프로토콜 ID.
	 * @param Data 송신 데이터 버퍼 포인터.
	 * @param Length 송신 데이터 길이(바이트).
	 * @note 기본 구현은 비어 있습니다.
	 */
	virtual void									OnSend(WORD MainId,WORD SubId,char *Data,WORD Length);

	/**
	 * @brief 완료된 수신 데이터를 파싱하여 TCP는 로직 큐로 전달하고 UDP는 즉시 처리합니다.
	 *
	 * @param Length 완료된 I/O에서 수신한 바이트 길이.
	 * @param client 수신 이벤트를 처리할 클라이언트 공유 참조.
	 * @note 객체 락(CThreadSync) 아래에서 동작합니다. UDP 경로는 파싱 직후 다음 IOCP 수신을 재등록하고 현재 스레드에서 ProcPacket()을 실행한 뒤 처리 소요 시간을 기록합니다.
	 */
	virtual void									OnRecv(DWORD Length, boost::shared_ptr<GSClient> client);

	/**
	 * @brief 연결 종료 요청을 받아 클라이언트의 종료 처리 흐름을 시작합니다.
	 *
	 * @param client 종료 처리할 클라이언트 공유 참조.
	 * @param isForce 미연결 상태여도 종료 처리를 강제 실행할지 여부 (기본값: false).
	 * @note 객체 락(CThreadSync) 아래에서 ProcDisconnect()를 호출합니다.
	 */
	virtual void									OnDisconnect(boost::shared_ptr<GSClient> client, bool isForce = false);

	/**
	 * @brief 연결 승인 뒤 활동 시각을 갱신하고 서버 Accept 훅과 연결 상태를 설정합니다.
	 *
	 * @param client 접속이 승인된 클라이언트 공유 참조.
	 * @note 객체 락(CThreadSync) 아래에서 서버의 Accept()를 호출한 뒤 연결 상태를 true로 설정합니다.
	 */
	virtual void									OnConnect(boost::shared_ptr<GSClient> client);

	/**
	 * @brief 패킷 큐에서 완성된 패킷을 꺼내 현재 처리기의 전송 방식별 콜백을 호출합니다.
	 *
	 * @param pClient 패킷 처리를 수행할 클라이언트 공유 참조.
	 * @note 활동 시각을 갱신한 뒤 TCP는 IProcess::Process(), UDP는 IProcess::Process2()를 호출합니다. UDP에서 처리기가 미설정이면 수신 데이터를 원격지로 에코 송신합니다.
	 */
	VOID											ProcPacket(boost::shared_ptr<GSClient> pClient);

	/**
	 * @brief 종료 작업을 로직 큐에 등록하고 연결 상태 해제 및 클라이언트 맵 제거를 수행합니다.
	 *
	 * @param pClient 종료 처리할 클라이언트 공유 참조.
	 * @param isForce 이미 미연결 상태여도 종료 처리를 강제 진행할지 여부 (기본값: false).
	 * @note 미연결 상태이면서 isForce가 false이고 처리기가 설정되어 있으면 중복 종료로 간주해 무시합니다.
	 */
	VOID											ProcDisconnect(boost::shared_ptr<GSClient> pClient,bool isForce = false);

	/**
	 * @brief 클라이언트 ID로 이 세션이 배정될 로직 스레드 인덱스를 계산합니다.
	 *
	 * @return GetId() % m_LogicThreadCnt로 계산된 로직 스레드 인덱스.
	 */
	WORD											GetMyTP();

	/**
	 * @brief 기준 인덱스와 클라이언트 ID로 이 세션이 사용할 DB 스레드 인덱스를 계산합니다.
	 *
	 * @param StartIndex DB 스레드 메시지 타입의 시작 인덱스 (기본값: MSG_TYPE_DB_1).
	 * @return StartIndex + (GetId() % m_DBThreadCnt)로 계산된 DB 스레드 인덱스.
	 */
	WORD											GetMyDBTP(WORD StartIndex = MSG_TYPE_DB_1);

	/**
	 * @brief 현재 TCP 소켓 핸들을 소켓 락 아래에서 닫아 IOCP 완료 경로로 연결이 정리되도록 합니다.
	 *
	 * @note TCP 소켓이 없으면(UDP 클라이언트 등) 아무 작업도 수행하지 않습니다.
	 */
	VOID											Close();

	/**
	 * @brief 생성 시 지정한 전송 방식을 반환합니다.
	 *
	 * @return 전송 방식 코드 (TCP 또는 UDP).
	 */
	BYTE											GetCreateType();

	/**
	 * @brief 생성 시 지정한 클라이언트 유형을 반환합니다.
	 *
	 * @return 클라이언트 유형 (CLIENT 또는 SERVER_CLIENT).
	 */
	ClientType										GetClientType();

	/**
	 * @brief 인바운드 클라이언트에 AcceptEx를 등록했던 TCP 리스너를 저장합니다.
	 *
	 * @param listener 이 클라이언트를 수락할 TCP 리스너 소켓의 공유 참조.
	 */
	void SetAcceptListener(boost::shared_ptr<GSPacketTCP> listener);

	/**
	 * @brief 인바운드 클라이언트가 접속한 TCP 리스너의 공유 참조를 반환합니다.
	 *
	 * @return 등록된 TCP 리스너 소켓의 상수 참조.
	 */
	const boost::shared_ptr<GSPacketTCP>& GetAcceptListener() const;

	/**
	 * @brief 종료 처리 중 이 클라이언트의 Accept 슬롯 보충 권한을 단 한 번만 선점합니다.
	 *
	 * @return 리스너가 있고 최초로 선점에 성공하면 true, 아니면 false를 반환합니다.
	 * @note std::atomic<bool>::exchange를 사용하여 중복 보충을 방지합니다.
	 */
	bool ClaimAcceptReplacement();

private:
	boost::shared_ptr<GSPacketTCP> m_AcceptListener;
	std::atomic<bool> m_AcceptReplacementClaimed{false};
	GSClient* m_DetachedPrevious = nullptr;
	GSClient* m_DetachedNext = nullptr;
	ULONGLONG m_DetachedAt = 0;
	DWORD m_DetachedId = 0;



	boost::shared_ptr<IProcess<int>>				m_Process;

	BYTE											m_CreateType;			//tcp,udp
	std::atomic<BOOL>								m_bConnected;

	boost::shared_ptr<GSPacketTCP>					m_TCPSocket;
	boost::shared_ptr<GSPacketUDP>					m_UDPSocket;

	std::atomic<DWORD>											m_AliveTime{0};

	BOOL											m_WillBeTerminated;
	DWORD											m_DBStamp;
	DWORD											m_DBStampTime;

	std::map<std::wstring,stPacketContext>			m_CheckAbuseMap;
	std::map<std::wstring,bool>						m_CheckCompleteMap;

	std::atomic<INT64> 											m_PairPlayerId{0};

public:
	LPVOID											m_GSServer;

	/**
	 * @brief 연결된 상대 객체의 식별자를 읽습니다.
	 *
	 * @return 현재 설정된 상대 객체(플레이어/프록시) 식별자.
	 */
	INT64											GetPair();

	/**
	 * @brief 연결된 상대 객체의 식별자를 설정합니다.
	 *
	 * @param Player 연결할 상대 객체의 식별자.
	 */
	void											SetPair(INT64 Player);

	//내가 삭제될 타임 종료후 iocp 메세지가 올수 있으므로 대기 했다가 제거
	DWORD											m_DeleteTime;



	ClientType										m_ClientType;

	int												m_TryCloseCount;

public:
	SOCKET											m_Socket;

};

#define GSCLIENT  GSClient

#define GSCLIENT_PTR  boost::shared_ptr<GSCLIENT>


//}	}
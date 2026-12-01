#pragma once

#include <concurrent_queue.h>
#include <condition_variable>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "GSClient.h"
#include "SRWLock.h"


namespace GSNetwork	{	namespace GSClientMgr	{

/**
 * @brief 클라이언트 ID 발급, SRWLock 기반 맵 소유권, 대기 Accept 제어, 지연 제거 및 상태 점검을 관리합니다.
 */
class GSClientMgr : public IHandler<IMessagePtr> ,  public GSGuard<GSClientMgr>
{
public:

	/**
	 * @brief 클라이언트 관리자 객체를 생성합니다.
	 */
	GSClientMgr();

	/**
	 * @brief 클라이언트 관리자 객체를 소멸합니다.
	 */
	~GSClientMgr(void);

	/**
	 * @brief 메시지 이벤트를 수신하는 기본 콜백입니다.
	 *
	 * @param Arg 전달된 메시지 포인터.
	 * @note 기본 구현은 아무 작업도 수행하지 않습니다.
	 */
	virtual void OnEvt(IMessagePtr Arg) {}

	/**
	 * @brief 유휴 세션, 지연 제거 대기열, UDP 포트 상태를 점검하고 진단 통계를 기록합니다.
	 *
	 * @note 유휴 일반 유저 세션에는 1바이트 프로브 송신(WriteRaw)으로 IOCP 단절 감지를 유도하며, UDP 포트의 통계 출력과 누락된 수신 복구를 수행합니다.
	 */
	VOID CheckAliveTime();

	//연결되어있는 소켓 갯수
	/**
	 * @brief 클라이언트 맵을 순회하여 연결 상태인 소켓 수를 집계합니다.
	 *
	 * @return 현재 연결되어 있는(GetConnected() != FALSE) 클라이언트 수.
	 * @note SnapshotClients()로 스냅샷을 획득한 뒤 락 외부에서 집계합니다.
	 */
	int  GetActiveSocketCount();

	
	/**
	 * @brief 전역 원자적 증가 카운터에서 새 클라이언트 ID를 발급합니다.
	 *
	 * @return 0부터 순차적으로 단조 증가하는 새 클라이언트 ID (재사용하지 않음).
	 * @note INT_MAX 도달 시 음수 오버플로우를 방지하기 위해 1부터 다시 시작합니다.
	 */
	int IncClientId();

	/**
	 * @brief TCP 리스너의 Accept 등록을 활성화합니다.
	 *
	 * @note 객체 락(CThreadSync) 아래에서 수락 허용 상태를 true로 전환합니다.
	 */
	void StartAccepting();

	/**
	 * @brief 진행 중인 Accept 등록이 끝난 뒤 새로운 Accept 등록을 차단합니다.
	 *
	 * @note 객체 락(CThreadSync) 아래에서 수락 허용 상태를 false로 전환합니다.
	 */
	void StopAccepting();

	/**
	 * @brief TCP 리스너의 Accept 등록이 활성화되어 있는지 확인합니다.
	 *
	 * @return Accept 등록이 허용된 상태이면 true, 중지 상태이면 false를 반환합니다.
	 */
	bool IsAccepting() const;

	/**
	 * @brief 완료 통지를 받은 Accept 작업을 미완료 집계에서 차감합니다.
	 *
	 * @note 미완료 Accept 수가 0에 도달하면 WaitForAccepts()에서 대기 중인 스레드를 깨웁니다.
	 */
	void CompleteAccept();

	/**
	 * @brief 미완료 Accept 통지가 모두 처리될 때까지 대기합니다.
	 *
	 * @note 리스닝 소켓을 닫은 뒤 호출하며, m_PendingAccepts가 0이 될 때까지 블로킹됩니다.
	 */
	void WaitForAccepts();

	/**
	 * @brief 기본 TCP 리스너에 요청한 수만큼 대기 Accept 클라이언트를 준비합니다.
	 *
	 * @param cnt 등록할 대기 Accept 클라이언트 수 (기본값: 1).
	 * @return 기본 리스너가 유효하고 모든 Accept 등록에 성공하면 TRUE, 아니면 FALSE를 반환합니다.
	 */
	BOOL NewClient(int cnt = 1);

	/**
	 * @brief 지정한 TCP 리스너에 새 대기 Accept 클라이언트를 등록합니다.
	 *
	 * @param listener AcceptEx를 등록할 TCP 리스너 소켓 공유 참조.
	 * @param count 등록할 대기 Accept 슬롯 수.
	 * @return 모든 슬롯의 초기화·맵 등록·AcceptEx 제출에 성공하면 TRUE, 수락 중지 상태이거나 인자가 유효하지 않거나 실패하면 FALSE를 반환합니다.
	 * @note 객체 락(CThreadSync) 아래에서 수행되며 AcceptEx 제출 실패나 예외 발생 시 미완료 Accept 집계와 맵 슬롯을 롤백합니다.
	 */
	BOOL NewClient(const boost::shared_ptr<GSPacketTCP>& listener, int count);

	//서버와의 연결을 위한 클라이언트 세션 생성
	/**
	 * @brief 외부 서버와의 연결에 사용할 TCP 클라이언트 세션을 생성하고 맵에 등록합니다.
	 *
	 * @return ClientType::SERVER_CLIENT로 생성된 클라이언트 공유 참조. 실패 시 빈 포인터를 반환합니다.
	 * @note 객체 락(CThreadSync) 아래에서 ID 할당, 압축 설정 반영 및 맵 등록을 수행합니다.
	 */
	GSCLIENT_PTR NewClient2();

	/**
	 * @brief 클라이언트 관리자 종료 훅입니다.
	 *
	 * @note 현재 구현에는 별도 정리 동작이 없습니다.
	 */
	VOID End();

	/**
	 * @brief ID로 등록된 클라이언트를 조회합니다.
	 *
	 * @param id 조회할 클라이언트 ID.
	 * @return 등록된 클라이언트 공유 참조. 미등록이거나 비워진 슬롯이면 빈 포인터를 반환합니다.
	 * @note boost::atomic_load로 동시 DelClient() 호출과 안전하게 공존합니다.
	 */
	GSCLIENT_PTR GetClient(int id);

	/**
	 * @brief 클라이언트의 소유 서버를 설정하고 맵에 공유 참조를 등록합니다.
	 *
	 * @param client 등록할 클라이언트 공유 참조.
	 * @return 등록에 성공하면 TRUE, client가 NULL이면 FALSE를 반환합니다.
	 * @note m_GSServer를 먼저 설정한 뒤 m_ClientsLock 쓰기 락 아래에서 맵에 등록합니다.
	 */
	BOOL AddClient(GSCLIENT_PTR client);

	/**
	 * @brief 현재 등록된 클라이언트를 찾아 5초 지연 제거 큐에 등록합니다.
	 *
	 * @param id 지연 제거를 예약할 클라이언트 ID.
	 * @return 대상 클라이언트가 존재하여 큐에 넣었으면 TRUE, 없으면 FALSE를 반환합니다.
	 */
	BOOL BookDelClient(int id);

	/**
	 * @brief 맵에서 해당 ID의 클라이언트를 삭제(erase)하고 분리된 객체의 생존 추적을 시작합니다.
	 *
	 * @param id 맵에서 제거할 클라이언트 ID.
	 * @return 항상 TRUE를 반환합니다.
	 * @note m_ClientsLock 쓰기 락 아래에서 항목을 완전히 삭제하며, 참조 해제와 MarkRemovedFromMap()은 락 외부에서 수행합니다.
	 */
	BOOL DelClient(int id);

	/**
	 * @brief 현재 맵에 등록된 모든 유효 클라이언트의 스냅샷 목록을 반환합니다.
	 *
	 * @return 현재 등록된 클라이언트 공유 참조 벡터.
	 * @note m_ClientsLock 읽기 락으로 복사본을 생성하므로 호출자는 락을 잡지 않은 채 안전하게 순회할 수 있습니다.
	 */
	std::vector<GSCLIENT_PTR> SnapshotClients();

	/**
	 * @brief 맵에 남아 있는 연결 상태의 모든 클라이언트에 소켓 닫기를 요청합니다.
	 */
	VOID AllCloseSocket();

	/**
	 * @brief 지정한 Pair ID(프록시 링크)에 연결된 일반 유저 세션만 닫습니다.
	 *
	 * @param pairId 종료할 일반 유저 세션들과 연결된 Pair ID.
	 * @note ClientType::CLIENT이면서 연결 상태이고 GetPair()가 일치하는 세션만 닫습니다.
	 */
	VOID CloseClientsByPair(INT64 pairId);

	concurrency::concurrent_queue<GSCLIENT_PTR>				 m_ReInsert_Queue;
	concurrency::concurrent_queue<GSCLIENT_PTR>				 m_Remove_Queue;

	/**
	 * @brief 새로 등록되는 클라이언트가 참조할 소유 서버 인스턴스를 지정합니다.
	 *
	 * @param pServer 소유 GSServer 인스턴스 포인터.
	 */
	void SetGSServer(LPVOID pServer)
	{
		m_GSServer = pServer;
	}

private:

	LPVOID m_GSServer;
	std::atomic<bool> m_Accepting{false};
	std::atomic<int> m_PendingAccepts{0};
	std::mutex m_AcceptCompletionLock;
	std::condition_variable m_AcceptsDrained;

	SRWLock m_ClientsLock;
	std::unordered_map<int, GSCLIENT_PTR> m_Clients;

};

}	}
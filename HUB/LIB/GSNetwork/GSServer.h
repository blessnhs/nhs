#pragma once

#include <concurrent_queue.h>
#include <concurrent_unordered_map.h>

#include "GSArgument.h"
#include "GSIocp.h"
#include "GSClientMgr.h"

namespace GSNetwork	{	namespace GSServer	{


typedef GSNetwork::GSSocket::GSPacket::GSPacketTCP::GSPacketTCP GSPacketTCP;

/**
 * @brief TCP 리스너, UDP 포트, 클라이언트 관리자와 IOCP 완료 콜백을 연결하는 서버 기반 클래스입니다.
 */
class GSServer : public GSIocp::GSIocp , public Singleton<GSServer>, public GSGuard<GSServer>
{
public:
	/**
	 * @brief 로직·DB 작업 큐로 전달되는 사용자 이벤트의 세부 유형을 정의합니다.
	 */
	enum USER_EVNT_TYPE
	{
		ONACCEPT=0,
		ONPACKET,
		ONCLOSE,
		ONQUERY,
		ONTIME,
		ONQUERY_RES,
	};

	/**
	 * @brief COM과 Winsock(2.2)을 초기화하고 클라이언트 관리자에 이 서버 인스턴스를 연결합니다.
	 */
	GSServer(void);

	/**
	 * @brief Winsock과 COM 초기화를 정리하고 서버 객체를 소멸합니다.
	 */
	~GSServer(void);

	/**
	 * @brief 서버 설정에 따라 작업 스레드, TCP·UDP 리스너 및 상태 점검 타이머를 시작합니다.
	 *
	 * @param arg 포트, 최대 접속 수, 로직·DB 스레드 수 등을 담은 서버 시작 설정.
	 * @return TCP 및 UDP 리스너 시작에 모두 성공하면 true, 하나라도 실패하면 false를 반환합니다.
	 * @note m_LogicThreadCnt가 MSG_TYPE_DB_1 이상이면 MSG_TYPE_DB_1 - 1로 보정한 뒤 MAINPROC 워커를 활성화합니다.
	 */
	bool														  Create(GSArgument arg);

	/**
	 * @brief IOCP와 TCP 리스닝 소켓을 초기화하고 리스너별 초기 AcceptEx 슬롯을 등록합니다.
	 *
	 * @return 모든 TCP 리스너 설정 및 초기 Accept 등록에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note m_TcpBindEndpoints가 비어 있으면 "0.0.0.0":m_BindPort로 단일 리스너를 생성합니다. 도중 실패나 예외 발생 시 End()로 정리합니다.
	 */
	BOOL														  BeginTCP();

	/**
	 * @brief UDP 포트를 바인딩하고 IOCP에 등록한 뒤 각 포트의 첫 비동기 수신을 제출합니다.
	 *
	 * @return 모든 UDP 포트 바인딩, IOCP 등록 및 첫 수신 제출에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 기본적으로 m_BindPort + 1, + 2, + 3 포트를 추가하여 바인딩하며 실패 시 End()를 호출합니다.
	 */
	BOOL														  BeginUDP();

	/**
	 * @brief TCP Accept와 UDP 수신이 모두 완료될 때까지 기다린 뒤 IOCP와 리스너 자원을 정리합니다.
	 *
	 * @note IOCP 워커 스레드 내부에서 호출하면 경고 로그를 남기고 즉시 반환하므로 반드시 외부 스레드에서 호출해야 합니다.
	 */
	VOID														  End(VOID);

	/**
	 * @brief 완료된 TCP·UDP 수신 데이터를 클라이언트에 전달하고 수신 바이트 및 I/O 집계를 갱신합니다.
	 *
	 * @param client_id 수신이 완료된 클라이언트 ID.
	 * @param dataLength 이번 I/O 완료로 수신한 바이트 길이.
	 * @note TCP는 다음 IOCP 수신 재등록 실패 시 OnDisconnected()를 호출하며, UDP는 예외 여부와 무관하게 CompleteIocpRead()를 보장합니다.
	 */
	virtual VOID												  OnRead(int client_id, DWORD dataLength);

	/**
	 * @brief 송신 완료 바이트를 누적하고 대상 클라이언트의 미완료 송신 카운트를 차감합니다.
	 *
	 * @param client_id 송신이 완료된 클라이언트 ID.
	 * @param dataLength 송신 완료된 바이트 길이.
	 */
	virtual VOID												  OnWrote(int client_id, DWORD dataLength);

	/**
	 * @brief 완료된 TCP Accept 소켓을 초기화하고 IOCP 등록, 첫 수신 등록 및 접속 콜백을 실행합니다.
	 *
	 * @param client_id AcceptEx가 완료된 클라이언트 ID.
	 * @note 해당 클라이언트 객체 락 아래에서 SO_UPDATE_ACCEPT_CONTEXT, IOCP 등록, 첫 수신 등록을 수행하며 실패 시 OnDisconnected(client_id, true)를 호출합니다.
	 */
	virtual VOID												  OnConnected(int client_id);

	/**
	 * @brief 필요 시 리스너에 대체 Accept 슬롯을 보충하고 클라이언트의 종료 콜백을 호출합니다.
	 *
	 * @param client_id 연결 종료를 처리할 클라이언트 ID.
	 * @param isForce 미연결 상태여도 종료 처리를 강제 실행할지 여부 (기본값: false).
	 */
	virtual VOID												  OnDisconnected(int client_id,bool isForce = false);

	/**
	 * @brief I/O 종류별 실패 완료를 집계하고 TCP 종료 또는 UDP 수신 재등록을 수행합니다.
	 *
	 * @param client_id 오류 또는 종료 통지를 받은 클라이언트 ID.
	 * @param type 실패한 I/O 유형 (IO_TYPE 열거값).
	 * @note TCP의 IO_WRITE 실패는 중복 종료와 Accept 폭증을 막기 위해 CloseSocket()만 호출해 IO_READ 경로로 단일 종료를 유도합니다.
	 */
	virtual VOID 												  OnDisconnected2(int client_id, int type);

	/**
	 * @brief 기본(첫 번째) TCP 리스닝 클라이언트의 공유 참조를 반환합니다.
	 *
	 * @return 기본 TCP 리스너 GSClient 공유 포인터. 시작 전이거나 종료 후에는 빈 포인터를 반환합니다.
	 * @note boost::atomic_load로 스레드 안전하게 읽습니다.
	 */
	GSCLIENT_PTR												  GetTcpListen();

	/**
	 * @brief 클라이언트 ID로 색인된 UDP 리스너 맵의 참조를 반환합니다.
	 *
	 * @return 등록된 UDP 리스너 맵에 대한 참조.
	 */
	concurrency::concurrent_unordered_map<DWORD, GSCLIENT_PTR>	 &GetUDPListenPorts();

	/**
	 * @brief 서버가 소유한 클라이언트 관리자의 참조를 반환합니다.
	 *
	 * @return 내부 GSClientMgr 인스턴스에 대한 참조.
	 */
	GSClientMgr::GSClientMgr									 &GetClientMgr();

	/**
	 * @brief 현재 서버에 적용된 시작 설정의 참조를 반환합니다.
	 *
	 * @return 내부 GSArgument 객체에 대한 참조.
	 */
	GSArgument													 &GetArgument();

	/**
	 * @brief 클라이언트 관리자를 통해 연결 상태인 모든 클라이언트 소켓을 닫습니다.
	 */
	VOID														  AllClose();

	/**
	 * @brief 클라이언트 맵에 등록된 모든 유효 클라이언트에 지정한 타입의 패킷 처리기를 설정합니다.
	 *
	 * @note 각 클라이언트에 U 타입 객체를 새로 할당해 SetProcess()로 연결합니다.
	 */
	template<class U>
	VOID														  SetHandler()
	{
		std::vector<GSCLIENT_PTR> clients = m_ClientMgr.SnapshotClients();
		for (const auto& client : clients)
		{
			if (client == NULL)
				continue;

			boost::shared_ptr<U> Handler(new U);
			client->SetProcess(Handler);
		}
	}

	/**
	 * @brief 클라이언트 관리자에서 지정한 ID의 클라이언트를 조회합니다.
	 *
	 * @param _Id 조회할 클라이언트 ID.
	 * @return 등록된 클라이언트 공유 참조. 없으면 빈 포인터를 반환합니다.
	 */
	GSCLIENT_PTR												  GetClient(DWORD _Id);

	/**
	 * @brief 애플리케이션 파생 클래스에서 구현하는 클라이언트 연결 종료 훅입니다.
	 *
	 * @param object 연결이 종료된 클라이언트 공유 참조.
	 * @return 종료 처리 성공 여부.
	 */
	virtual BOOL												  Disconnect(GSCLIENT_PTR object) = 0;

	/**
	 * @brief 애플리케이션 파생 클래스에서 구현하는 클라이언트 접속 승인 후 초기화 훅입니다.
	 *
	 * @param object 접속이 승인된 클라이언트 공유 참조.
	 */
	virtual VOID												  Accept(GSCLIENT_PTR object) = 0;


	/**
	 * @brief gzip으로 압축된 바이트 문자열의 압축을 해제합니다.
	 *
	 * @param data gzip 압축된 입력 문자열.
	 * @return 압축이 해제된 원본 문자열.
	 */
	std::string decompress(const std::string& data);

	/**
	 * @brief 입력 문자열을 gzip 최고 압축률로 압축합니다.
	 *
	 * @param data 압축할 원본 문자열.
	 * @return gzip으로 압축된 바이트 문자열.
	 */
	std::string compress(const std::string& data);



public:
	atomic<unsigned long long>		TotalRecvBytes;

	atomic<unsigned long long>		TotalSendBytes;


private:


	GSClientMgr::GSClientMgr									  m_ClientMgr;

	GSCLIENT_PTR m_PrimaryTcpListener;
	std::vector<GSCLIENT_PTR> m_TcpListeners;
	concurrency::concurrent_unordered_map<DWORD,GSCLIENT_PTR>	  m_UDPListenPorts;
	concurrency::concurrent_queue<boost::shared_ptr<GSSocket::GSSocketUDP::GSSocketUDP>>			  m_FreePorts;

protected:
	GSArgument													  m_Arguments;
	int															  m_EvtClientId;
};

}	}

#define GSSERVER GSNetwork::GSServer::GSServer
#pragma once

#include "GSEventSelect.h"

#include "GSPacketTCP.h"
#include "GSPacketUDP.h"

namespace GSNetwork { namespace GSEventSelect {	namespace GSClientModule	{

typedef GSNetwork::GSSocket::GSPacket::GSPacketTCP::GSPacketTCP GSPacketTCP;
typedef GSNetwork::GSSocket::GSPacket::GSPacketUDP::GSPacketUDP GSPacketUDP;

/**
 * @brief WSAEventSelect 기반으로 클라이언트용 TCP·UDP 소켓 이벤트 처리와 수신 패킷 큐를 제공합니다.
 */
class GSClientModule : public GSEventSelect
{
public:
	/**
	 * @brief 클라이언트 모듈의 초기 상태를 설정합니다.
	 */
	GSClientModule(VOID);

	/**
	 * @brief 클라이언트 모듈 객체를 소멸합니다.
	 */
	virtual ~GSClientModule(VOID);

private:
	GSPacketTCP	mTCPSession;
	GSPacketUDP	mUDPSession;


	std::queue<std::shared_ptr<READ_PACKET_INFO>>		m_ReadPacketQueue;					

	BOOL			IsUdp;

public:
	/**
	 * @brief 원격 서버로 TCP 연결을 맺고 WSAEventSelect 기반 소켓 이벤트 처리를 시작합니다.
	 *
	 * @param remoteAddress 접속할 원격 서버의 IPv4 주소 문자열.
	 * @param remotePort 접속할 원격 서버의 TCP 포트 번호 (1 이상).
	 * @return 소켓 초기화, 생성, 이벤트 등록 및 연결에 모두 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 중간 단계에서 실패하면 End()를 호출해 자원을 정리합니다.
	 */
	BOOL			BeginTcp(LPSTR remoteAddress, USHORT remotePort);

	/**
	 * @brief 지정 로컬 포트에 UDP 소켓을 바인딩하고 소켓 이벤트 처리를 시작합니다.
	 *
	 * @param remotePort 로컬에 바인딩할 UDP 포트 번호.
	 * @return UDP 소켓 생성·바인딩 및 이벤트 등록에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 성공 시 UDP 모드로 전환되며, 중간 단계에서 실패하면 End()를 호출해 자원을 정리합니다.
	 */
	BOOL			BeginUdp(USHORT remotePort);

	/**
	 * @brief 클라이언트 모듈의 활성 세션과 이벤트 선택 자원을 정리합니다.
	 *
	 * @return 항상 TRUE를 반환합니다.
	 */
	BOOL			End(VOID);

	/**
	 * @brief 현재 전송 방식 세션의 로컬 IP 조회를 호출합니다.
	 *
	 * @param pIP 로컬 IP 조회 함수에 전달되는 문자열 인수 (값으로 전달됨).
	 * @return 기반 세션의 GetLocalIP() 호출 결과.
	 * @note pIP가 값으로 전달되므로 호출자의 문자열 객체에는 조회 결과가 반영되지 않습니다.
	 */
	BOOL			GetLocalIP(string pIP);

	/**
	 * @brief 현재 전송 방식 세션에 바인딩된 로컬 포트를 반환합니다.
	 *
	 * @return 바인딩된 로컬 포트 번호. 조회 실패 시 0을 반환합니다.
	 */
	USHORT			GetLocalPort(VOID);

	/**
	 * @brief 수신 큐의 맨 앞 패킷을 꺼내 호출자 버퍼에 복사합니다.
	 *
	 * @param protocol 꺼낸 패킷의 프로토콜 ID를 저장할 출력 참조.
	 * @param packet 패킷 데이터를 복사받을 출력 버퍼 (최소 MAX_BUFFER_LENGTH 바이트 필요).
	 * @param packetLength 패킷 데이터 길이를 저장할 출력 참조.
	 * @return 패킷을 꺼내 복사했으면 TRUE, 수신 큐가 비어 있으면 FALSE를 반환합니다.
	 */
	BOOL			ReadPacket(WORD &protocol, BYTE *packet, WORD &packetLength);

	/**
	 * @brief TCP 패킷을 작성하여 전송하고 송신 완료 후처리를 호출합니다.
	 *
	 * @param protocol 메인 프로토콜 ID.
	 * @param Subprotocol 서브 프로토콜 ID.
	 * @param packet 전송할 페이로드 버퍼.
	 * @param packetLength 페이로드 크기(바이트).
	 * @return 패킷 전송과 WriteComplete()가 모두 성공하면 TRUE, 아니면 FALSE를 반환합니다.
	 */
	BOOL			WritePacket(WORD protocol, WORD Subprotocol,const BYTE *packet, WORD packetLength);

protected:
	/**
	 * @brief 소켓 읽기 이벤트를 받아 현재 전송 방식에 맞춰 패킷을 파싱하고 수신 큐에 적재합니다.
	 */
	VOID			OnIoRead(VOID);
};

}	}	}
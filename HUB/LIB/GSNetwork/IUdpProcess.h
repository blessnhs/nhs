#pragma once

#include "IProcess.h"
#include "MessageMapDef.h"
#include "IPlayerProcess.h"

/**
 * @brief UDP 패킷 수신 및 관련 프로토콜 처리를 위한 기반 프로세서 클래스입니다.
 */
class IUdpProcess : public GSNetwork::IPlayerProcess::IPlayerProcess
{
public:
	/**
	 * @brief UDP 패킷 처리기를 생성합니다.
	 */
	IUdpProcess(void);
	/**
	 * @brief UDP 패킷 처리기를 파괴합니다.
	 */
	~IUdpProcess(void);

	/**
	 * @brief TCP 패킷 처리 인터페이스의 기본 구현입니다.
	 *
	 * @param pBuffer 파싱된 패킷 버퍼(`XDATA`)의 공유 포인터.
	 * @param pClient 대상 클라이언트 세션의 공유 포인터.
	 * @note UDP 전용 처리기이므로 기본 구현은 아무 동작도 수행하지 않습니다.
	 */
	VOID Process(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient) {}
	/**
	 * @brief 원격 주소 및 포트 정보와 함께 수신된 UDP 패킷을 처리합니다.
	 *
	 * @param pBuffer 파싱된 UDP 패킷 버퍼(`XDATA`)의 공유 포인터.
	 * @param pClient 패킷을 수신한 클라이언트/소켓 세션의 공유 포인터.
	 * @param remoteaddress 송신 원격 피어의 IP 주소 문자열.
	 * @param remoteport 송신 원격 피어의 포트 번호.
	 * @note 현재 기본 구현은 비어 있습니다.
	 */
	VOID Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport);

	
	/**
	 * @brief UDP 방 입장(`ENTER_ROOM`) 프로토콜 패킷을 처리합니다.
	 *
	 * @param pBuffer 파싱된 패킷 버퍼(`XDATA`)의 공유 포인터.
	 * @param pClient 대상 클라이언트 세션의 공유 포인터.
	 * @note 현재 기본 구현은 비어 있습니다.
	 */
	VOID ENTER_ROOM(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient);
	//VOID CLOSE_RELAYSVR(LPVOID Data,DWORD Length);

	//VOID BROADCAST_NTY(LPVOID Data,DWORD Length);

	//VOID CREATE_UDP_SOCKET_NTY(LPVOID Data,DWORD Length);


protected:

	DECLARE_MSG_MAP(IUdpProcess)
};


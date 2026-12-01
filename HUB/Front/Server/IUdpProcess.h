#pragma once

#include "IProcess.h"
#include "MessageMapDef.h"
#include "IPlayerProcess.h"

/**
 * @brief Front 서버의 UDP 패킷을 프로토콜 ID에 따라 분기 처리하는 프로세서 클래스입니다.
 */
class IUdpProcess : public GSNetwork::IPlayerProcess::IPlayerProcess
{
public:
	/**
	 * @brief IUdpProcess 인스턴스를 생성합니다.
	 */
	IUdpProcess(void);

	/**
	 * @brief IUdpProcess 인스턴스를 소멸합니다.
	 */
	~IUdpProcess(void);

	/**
	 * @brief TCP 패킷 수신 처리 인터페이스입니다.
	 *
	 * @param pBuffer 수신한 패킷 데이터 버퍼.
	 * @param pClient 관련 클라이언트 세션 객체.
	 * @note UDP 전용 프로세서이므로 빈 구현으로 유지됩니다.
	 */
	VOID Process(boost::shared_ptr<XDATA> pBuffer,boost::shared_ptr<GSClient> pClient) {}

	/**
	 * @brief 수신한 UDP 패킷의 MainId에 따라 해당 UDP 핸들러를 호출합니다.
	 *
	 * @param pBuffer 수신한 UDP 패킷 데이터 버퍼.
	 * @param pClient 수신 소켓을 소유한 클라이언트 세션 객체.
	 * @param remoteaddress 송신자 원격 IP 주소.
	 * @param remoteport 송신자 원격 포트 번호.
	 * @note UDP_PROTOCOL::REG_USER_UDP와 UDP_PROTOCOL::BROAD_ROOM 프로토콜을 분기합니다.
	 */
	VOID Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport);

	/**
	 * @brief 사용자 UDP 원격 주소 등록 요청 패킷을 처리합니다.
	 *
	 * @param pBuffer UID와 RID(각 WORD)가 담긴 수신 패킷 버퍼.
	 * @param pClient 관련 클라이언트 세션 객체.
	 * @param remoteaddress 송신자 원격 IP 주소.
	 * @param remoteport 송신자 원격 포트 번호.
	 * @note 패킷 길이가 WORD 2개 미만이면 즉시 반환하며, 현재 플레이어 매핑 갱신 로직은 주석 처리되어 있습니다.
	 */
	VOID REG_USER_UDP(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport);

	/**
	 * @brief 방 단위 UDP 브로드캐스트 요청 패킷을 처리합니다.
	 *
	 * @param pBuffer UID와 RID(각 WORD)가 담긴 수신 패킷 버퍼.
	 * @param pClient 관련 클라이언트 세션 객체.
	 * @param remoteaddress 송신자 원격 IP 주소.
	 * @param remoteport 송신자 원격 포트 번호.
	 * @note 패킷 길이가 WORD 2개 미만이면 즉시 반환하며, 현재 방 멤버 대상 전송 로직은 주석 처리되어 있습니다.
	 */
	VOID BROAD_CAST_ROOM_UDP(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport);
	//VOID CLOSE_RELAYSVR(LPVOID Data,DWORD Length);

	//VOID BROADCAST_NTY(LPVOID Data,DWORD Length);

	//VOID CREATE_UDP_SOCKET_NTY(LPVOID Data,DWORD Length);


protected:

	DECLARE_MSG_MAP(IUdpProcess)
};


#pragma once

#include "IProcess.h"
#include "MessageMapDef.h"
#include "IPlayerProcess.h"

/**
 * @brief UDP 프로토콜 패킷을 수신하여 프로토콜별로 분기 처리하는 핸들러 클래스입니다.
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
	 * @brief TCP 패킷 처리를 위한 인터페이스 구현입니다.
	 *
	 * @param pBuffer 수신 패킷 버퍼.
	 * @param pClient 수신 클라이언트 세션 객체.
	 * @note UDP 전용 핸들러이므로 동작하지 않는 빈 구현입니다.
	 */
	VOID Process(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient) {}

	/**
	 * @brief 수신된 UDP 패킷의 MainId에 따라 등록 또는 방 브로드캐스트 핸들러로 분기합니다.
	 *
	 * @param pBuffer 수신된 UDP 패킷 버퍼.
	 * @param pClient 수신 소켓을 소유한 클라이언트 객체.
	 * @param remoteaddress 송신자 원격 IP 주소.
	 * @param remoteport 송신자 원격 포트 번호.
	 */
	VOID Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport);

	/**
	 * @brief 페이로드에서 사용자 ID와 방 ID를 추출해 UDP 사용자 등록 요청을 처리합니다.
	 *
	 * @param Data 페이로드 시작 포인터(선두에 WORD UID, WORD RID 포함).
	 * @param Length 페이로드 바이트 길이.
	 * @param pClient 수신 소켓을 소유한 클라이언트 객체.
	 * @param remoteaddress 송신자 원격 IP 주소.
	 * @param remoteport 송신자 원격 포트 번호.
	 * @note 현재 구현에서는 플레이어 조회까지만 수행하며 원격 UDP 주소 저장 로직은 주석 처리되어 있습니다.
	 */
	VOID REG_USER_UDP(LPVOID Data,DWORD Length, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport);

	/**
	 * @brief 페이로드에서 사용자 ID와 방 ID를 추출해 방 단위 UDP 브로드캐스트 요청을 처리합니다.
	 *
	 * @param Data 페이로드 시작 포인터(선두에 WORD UID, WORD RID 포함).
	 * @param Length 페이로드 바이트 길이.
	 * @param pClient 수신 소켓을 소유한 클라이언트 객체.
	 * @param remoteaddress 송신자 원격 IP 주소.
	 * @param remoteport 송신자 원격 포트 번호.
	 * @note 현재 구현에서는 플레이어 조회까지만 수행하며 방 멤버 전송 루프는 주석 처리되어 있습니다.
	 */
	VOID BROAD_CAST_ROOM_UDP(LPVOID Data, DWORD Length, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport);
	//VOID CLOSE_RELAYSVR(LPVOID Data,DWORD Length);

	//VOID BROADCAST_NTY(LPVOID Data,DWORD Length);

	//VOID CREATE_UDP_SOCKET_NTY(LPVOID Data,DWORD Length);


protected:

	DECLARE_MSG_MAP(IUdpProcess)
};


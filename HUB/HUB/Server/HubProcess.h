#pragma once

/**
 * @brief Front 프록시를 통해 전달된 클라이언트 패킷을 HUB_PACKET 레지스트리로 분기하는 핸들러 클래스입니다.
 *
 * @note 패킷 핸들러는 HUB_PACKET(...) 매크로로 아래 파일에 정의되어 자동 등록됩니다.
 *       - HubPackets_Account.cpp : VERSION, LOGIN, RECONNECT, CLIENT_LOGOUT, VERIFY_PURCHASE
 *       - HubPackets_Room.cpp    : CREATE/ENTER/LEAVE/LIST ROOM, PASS_THROUGH, MPEG2TS
 *       - HubPackets_Camera.cpp  : AV_FRAME, BITMAP, AUDIO, CAMERA_*, STOP_STREAM, MACHINE_STATUS
 *       - HubPackets_Board.cpp   : NOTICE, PRAY, QNA
 *       - HubPackets.cpp         : 새 패킷 (tools/add_packet 이 자동 추가)
 *       사용법은 PacketRegistry.h 참고.
 */
class HubProcess : public GSNetwork::IPlayerProcess::IPlayerProcess
{
public:
	HubProcess(void);
	~HubProcess(void);

	/**
	 * @brief 수신된 TCP 패킷의 생존 시각을 갱신하고 MainId 에 등록된 HUB_PACKET 핸들러를 호출합니다.
	 *
	 * @param pBuffer 수신된 패킷 버퍼(Reserve2에 Front 유저 세션 ID 포함).
	 * @param Client 패킷을 전달한 Front 프록시 세션 객체.
	 */
	virtual VOID Process(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> Client);

	/**
	 * @brief UDP 패킷 처리 인터페이스입니다. (TCP 전용이라 빈 구현)
	 */
	virtual VOID Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport) {}
};

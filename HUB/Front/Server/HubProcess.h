#pragma once

/**
 * @brief HUB 서버로부터 수신한 응답 패킷을 대상 클라이언트로 중계하는 패킷 프로세서 클래스입니다.
 */
class HubProcess : public GSNetwork::IPlayerProcess::IPlayerProcess
{
public:
	/**
	 * @brief HubProcess 인스턴스를 생성합니다.
	 */
	HubProcess(void);

	/**
	 * @brief HubProcess 인스턴스를 소멸합니다.
	 */
	~HubProcess(void);


	/**
	 * @brief HUB 서버로부터 수신한 TCP 패킷을 대상 클라이언트로 중계하거나 강제 종료를 처리합니다.
	 *
	 * @param pBuffer 수신한 패킷 데이터 버퍼 (Reserve2에 대상 클라이언트 세션 ID 포함).
	 * @param Client 패킷을 수신한 HUB 프록시 세션 객체.
	 * @note 프로토콜이 ID_PKT_CLIENT_KICK이면 대상 클라이언트 세션을 닫고,
	 *       그 외 패킷은 RelayPacket으로 그대로 전달합니다.
	 */
	virtual VOID Process(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> Client);

	/**
	 * @brief UDP 패킷 수신 처리 인터페이스입니다.
	 *
	 * @param pBuffer 수신한 패킷 데이터 버퍼.
	 * @param pClient 관련 클라이언트 세션 객체.
	 * @param remoteaddress 송신자 원격 IP 주소.
	 * @param remoteport 송신자 원격 포트 번호.
	 * @note HubProcess에서는 사용하지 않는 빈 구현입니다.
	 */
	virtual VOID Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport) {}

protected:

	DECLARE_MSG_MAP(HubProcess)

};


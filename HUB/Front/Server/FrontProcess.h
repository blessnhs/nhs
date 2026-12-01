#pragma once

/**
 * @brief 외부 클라이언트로부터 수신한 패킷을 연결된 HUB 프록시 서버로 중계하는 패킷 프로세서 클래스입니다.
 */
class FrontProcess : public GSNetwork::IPlayerProcess::IPlayerProcess
{
public:
	/**
	 * @brief FrontProcess 인스턴스를 생성합니다.
	 */
	FrontProcess(void);

	/**
	 * @brief FrontProcess 인스턴스를 소멸합니다.
	 */
	~FrontProcess(void);


	/**
	 * @brief 클라이언트 TCP 패킷을 검증한 뒤 고정된 HUB 프록시 세션으로 원문 그대로 중계합니다.
	 *
	 * @param pBuffer 수신한 패킷 데이터 버퍼.
	 * @param Client 패킷을 전송한 클라이언트 세션 객체.
	 * @note 내부 서버 전용 프로토콜(ID_PKT_CLIENT_LOGOUT_REQ, ID_PKT_CLIENT_KICK)은 차단하며,
	 *       압축 해제 없이 RelayPacket으로 전달합니다.
	 */
	virtual VOID Process(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> Client);

	/**
	 * @brief UDP 패킷 수신 처리 인터페이스입니다.
	 *
	 * @param pBuffer 수신한 패킷 데이터 버퍼.
	 * @param pClient 관련 클라이언트 세션 객체.
	 * @param remoteaddress 송신자 원격 IP 주소.
	 * @param remoteport 송신자 원격 포트 번호.
	 * @note FrontProcess에서는 사용하지 않는 빈 구현입니다.
	 */
	virtual VOID Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport) {}

protected:

	DECLARE_MSG_MAP(FrontProcess)

};


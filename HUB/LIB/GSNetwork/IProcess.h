#pragma once

class GSClient;

/**
 * @brief 파싱 완료된 TCP 및 UDP 패킷을 상위 로직으로 전달하는 추상 패킷 처리 인터페이스입니다.
 */
template<class T>
class IProcess
{
public:
	/**
	 * @brief 패킷 처리 인터페이스를 생성합니다.
	 */
	IProcess(void){}
	/**
	 * @brief 패킷 처리 인터페이스의 가상 소멸자입니다.
	 */
	virtual  ~IProcess(void){}

	/**
	 * @brief 대상 클라이언트 세션에서 수신한 TCP 패킷을 처리하는 순수 가상 메서드입니다.
	 *
	 * @param pBuffer 파싱된 패킷 버퍼(`XDATA`)의 공유 포인터.
	 * @param pClient 패킷을 송신한 클라이언트 세션의 공유 포인터.
	 */
	virtual VOID Process(boost::shared_ptr<XDATA> pBuffer,boost::shared_ptr<GSClient> pClient) = 0;
	/**
	 * @brief 대상 클라이언트 포트로 수신한 UDP 패킷과 송신자 주소를 처리하는 순수 가상 메서드입니다.
	 *
	 * @param pBuffer 파싱된 패킷 버퍼(`XDATA`)의 공유 포인터.
	 * @param pClient 패킷을 수신한 클라이언트/소켓 세션의 공유 포인터.
	 * @param remoteaddress UDP 패킷을 보낸 원격 피어의 IP 주소 문자열.
	 * @param remoteport UDP 패킷을 보낸 원격 피어의 포트 번호.
	 */
	virtual VOID Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport) = 0;
	

	int pOwnerId;
};


#pragma once

class GSClient;

namespace GSNetwork	{	namespace IClientSession	{

/**
 * @brief 클라이언트 패킷 송수신과 연결 수명 주기 이벤트를 처리하는 추상 세션 콜백 인터페이스입니다.
 */
class IClientSession
{
public:
	/**
	 * @brief 클라이언트 세션 인터페이스를 생성합니다.
	 */
	IClientSession(void);
	/**
	 * @brief 클라이언트 세션 인터페이스의 가상 소멸자입니다.
	 */
	virtual ~IClientSession(void);

	/**
	 * @brief 지정한 프로토콜 ID와 페이로드 데이터를 클라이언트로 송신합니다.
	 *
	 * @param MainId 패킷 주 프로토콜 ID.
	 * @param SubId 패킷 보조 프로토콜 ID.
	 * @param Data 전송할 페이로드 버퍼 포인터.
	 * @param Length 전송할 페이로드 길이(바이트).
	 */
	virtual void OnSend(WORD MainId,WORD SubId,char *Data,WORD Length) = 0;
	/**
	 * @brief 수신 완료된 바이트 수와 대상 클라이언트 세션을 받아 패킷 파싱 및 처리를 시작합니다.
	 *
	 * @param Length 수신 완료된 데이터 길이(바이트).
	 * @param Client 데이터를 수신한 클라이언트 객체의 공유 포인터.
	 */
	virtual void OnRecv(DWORD Length, boost::shared_ptr<GSClient> Client) = 0;
	/**
	 * @brief 대상 클라이언트 세션의 연결 종료 이벤트를 처리합니다.
	 *
	 * @param isForce 강제 연결 종료 여부. 기본값은 `false`입니다.
	 * @note 첫 번째 unnamed 매개변수는 연결이 종료되는 대상 `GSClient` 공유 포인터입니다.
	 */
	virtual void OnDisconnect(boost::shared_ptr<GSClient>,bool isForce = false) = 0;
	/**
	 * @brief 대상 클라이언트 세션의 연결 수락 완료 후 초기화 처리를 수행합니다.
	 *
	 * @note unnamed 매개변수는 새로 연결된 대상 `GSClient` 공유 포인터입니다.
	 */
	virtual void OnConnect(boost::shared_ptr<GSClient>) = 0;
};

}	}
#pragma once

class Player;

typedef GSNetwork::GSObject::GSObject GSObject;

/**
 * @brief 비동기 플레이어 인증 요청 시 토큰, 기기 정보 및 Front 라우팅 정보를 보관하는 컨텍스트 클래스입니다.
 */
class RequestPlayerAuth : public GSObject
{
public:
	/**
	 * @brief RequestPlayerAuth 객체를 생성합니다.
	 */
	RequestPlayerAuth(void) 
	{
	}

	/**
	 * @brief RequestPlayerAuth 객체를 소멸합니다.
	 */
	~RequestPlayerAuth(void) {}

	std::string token;
	INT64 Index;
	int Result;
	int channel;

	std::string MachineId;
	std::string MachineModel;
	std::string Ip;

	DWORD ForntId;		//프런트 서버 아이디(어떤서버)
	DWORD FrontSid;		//프런트 서버안에서 어떤 소켓 클라이언트인지
};


/**
 * @brief 비동기 인앱 결제 검증 요청 시 토큰, 구매 정보, 플레이어 및 Front 라우팅 정보를 보관하는 컨텍스트 클래스입니다.
 */
class RequestVerifyPurchase : public GSObject
{
public:
	/**
	 * @brief RequestVerifyPurchase 객체를 생성합니다.
	 */
	RequestVerifyPurchase(void)
	{
	}

	/**
	 * @brief RequestVerifyPurchase 객체를 소멸합니다.
	 */
	~RequestVerifyPurchase(void) {}

	std::string token;
	

	std::string PacketId;
	std::string PurchaseId;

	boost::shared_ptr<Player> pPlayer;

	DWORD ForntId;		//프런트 서버 아이디(어떤서버)
	DWORD FrontSid;		//프런트 서버안에서 어떤 소켓 클라이언트인지
};

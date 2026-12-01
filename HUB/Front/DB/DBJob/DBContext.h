#pragma once

class Player;

typedef GSNetwork::GSObject::GSObject GSObject;

/**
 * @brief 플레이어 인증 요청 및 결과를 전달하기 위한 DB 작업 컨텍스트 클래스입니다.
 */
class RequestPlayerAuth : public GSObject
{
public:
	/**
	 * @brief RequestPlayerAuth 인스턴스를 생성합니다.
	 */
	RequestPlayerAuth(void) 
	{
	}

	/**
	 * @brief RequestPlayerAuth 인스턴스를 소멸합니다.
	 */
	~RequestPlayerAuth(void) {}

	std::string id;
	std::string pwd;
	std::string SessionKey;
	INT64 Index;
	int Result;
	int channel;
};

#pragma once

#include "common.h"
#include <boost/shared_ptr.hpp>

namespace GSNetwork {


/**
 * @brief 플레이어 로그인 인증 요청 정보(계정, 비밀번호, 세션 키)와 조회 결과(캐릭터 목록, 인덱스, 결과 코드)를 보관하는 DB 작업 객체 클래스입니다.
 */
class RequestPlayerAuth : public GSOBJECT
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

	std::string Account;
	std::string Passwd;
	std::string SessionKey;
	std::string CharName[MAX_CHAR_CNT];

	DWORD Index;
	int Result;
	

};


}
#define  RequestPlayerAuthPtr boost::shared_ptr<RequestPlayerAuth>


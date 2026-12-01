#pragma once

#include "common.h"
#include <boost/shared_ptr.hpp>

/**
 * @brief 플레이어 연결 종료 시 동시 접속자 테이블에서 해당 계정을 제거하기 위한 DB 작업 객체 클래스입니다.
 */
class ClosePlayer : public GSOBJECT
{
public:
	/**
	 * @brief ClosePlayer 객체를 생성하고 객체 메모리를 0으로 초기화합니다.
	 */
	ClosePlayer(void) 
	{
		memset(this,0,sizeof(ClosePlayer));
	}

	/**
	 * @brief ClosePlayer 객체를 소멸합니다.
	 */
	~ClosePlayer(void) {}

	wstring AccountId;
};

#define  ClosePlayerPtr boost::shared_ptr<ClosePlayer>


#pragma once

#include "common.h"
#include <boost/shared_ptr.hpp>

typedef GSNetwork::GSObject::GSObject GSObject;

/**
 * @brief 동시 접속자 테이블(GW_CONCURRENTUSER) 전체 초기화 DB 작업을 표현하는 작업 객체 클래스입니다.
 */
class ClearConcurrent : public GSObject
{
public:
	/**
	 * @brief ClearConcurrent 객체를 생성합니다.
	 */
	ClearConcurrent(void) 
	{
		
	}

	/**
	 * @brief ClearConcurrent 객체를 소멸합니다.
	 */
	~ClearConcurrent(void) {}
};

#define  ClearConcurrentPtr boost::shared_ptr<ClearConcurrent>


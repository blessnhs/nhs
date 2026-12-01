#pragma once


#include "GSFactory.h"
#include "TemplateStrategyPattern.h"

#include "GSTAllocator.h"
#include "SingleTonHolder.h"

namespace GSNetwork	{

/**
 * @brief GSTAllocator 기능을 싱글턴으로 제공하는 메모리 할당기 클래스입니다.
 */
class GSAllocator : public GSTAllocator , public Singleton<GSAllocator>
{
public:
	/**
	 * @brief GSAllocator 객체를 생성합니다.
	 */
	GSAllocator(void);

	/**
	 * @brief GSAllocator 객체를 소멸합니다.
	 */
	~GSAllocator(void);
};

}

#define ALLOCATOR Singleton<GSNetwork::GSAllocator>::Instance()


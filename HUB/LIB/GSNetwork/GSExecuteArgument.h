#include "ICommand.h"
#include "./IMessage.h"
#include "GSProactorImpl.h"

namespace GSFrames	{	namespace GSProactorImpl	{

/**
 * @brief 프로액터(GSProactorImpl) 작업 실행 시 전달되는 컨텍스트 인자 클래스입니다.
 */
class GSExecuteArgument
{
public:
	/**
	 * @brief GSExecuteArgument 객체를 생성하고 포인터와 실행 유형을 기본값으로 초기화합니다.
	 */
	GSExecuteArgument()		{	m_ProcactorImpl = NULL;	m_ExecuteType = 0;	}

	/**
	 * @brief GSExecuteArgument 객체를 소멸합니다.
	 */
	~GSExecuteArgument()	{}

	GSProactorImpl	*m_ProcactorImpl;
	int				m_ExecuteType;
	int				m_Id;

};

}	}
#pragma once

#include "ICommand.h"
#include "IMessage.h"

namespace Hub	{

/**
 * @brief 비동기 DB 쿼리 응답 데이터와 결과 코드를 전달하기 위한 템플릿 메시지 클래스입니다.
 */
template<class T>
class MSG_PLAYER_QUERY_RES : public IMessage
{
public:
	/**
	 * @brief MSG_PLAYER_QUERY_RES 인스턴스를 생성합니다.
	 */
	MSG_PLAYER_QUERY_RES()  {}

	/**
	 * @brief MSG_PLAYER_QUERY_RES 인스턴스를 소멸합니다.
	 */
	~MSG_PLAYER_QUERY_RES() {}

	T			*pResponse;
	WORD		Result;

	/**
	 * @brief 쿼리 응답 메시지를 실행하는 인터페이스 메서드입니다.
	 *
	 * @param Param 실행 시 전달되는 컨텍스트 매개변수 포인터.
	 * @note 기본 템플릿 구현은 비어 있습니다.
	 */
	void Execute(LPVOID Param)
	{
	}

	/**
	 * @brief 쿼리 응답 메시지의 실행을 되돌리는 인터페이스 메서드입니다.
	 *
	 * @note 기본 템플릿 구현은 비어 있습니다.
	 */
	void Undo(){}
};

}
#pragma once

#include "ICommand.h"
#include "IMessage.h"

namespace Front	{

/**
 * @brief 플레이어 DB 쿼리 응답 결과를 전달하기 위한 템플릿 메시지 클래스입니다.
 *
 * @note 응답 객체 포인터 타입을 템플릿 매개변수 T로 지정하며 IMessage 인터페이스를 구현합니다.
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
	 * @brief 쿼리 응답 메시지를 실행합니다.
	 *
	 * @param Param 실행 컨텍스트 매개변수 포인터.
	 * @note 현재는 빈 구현입니다.
	 */
	void Execute(LPVOID Param)
	{
	}

	/**
	 * @brief 메시지 실행을 되돌립니다.
	 *
	 * @note 현재는 빈 구현입니다.
	 */
	void Undo(){}
};

}
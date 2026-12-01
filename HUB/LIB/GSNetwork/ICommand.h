#pragma once

#include "GSObject.h"


/**
 * @brief 실행 및 취소 가능한 명령(Command) 패턴을 정의하는 추상 인터페이스입니다.
 */
class ICommand
{
public:
	/**
	 * @brief 명령 인터페이스를 생성합니다.
	 */
	ICommand() {}
	/**
	 * @brief 명령 인터페이스를 파괴합니다.
	 */
	~ICommand(){}

	/**
	 * @brief 전달받은 인자를 사용하여 명령을 실행하는 순수 가상 메서드입니다.
	 *
	 * @param Param 명령 실행에 필요한 사용자 정의 인자 포인터.
	 */
	virtual void Execute(LPVOID Param) = 0;
	/**
	 * @brief 실행된 명령의 효과를 되돌리는 순수 가상 메서드입니다.
	 */
	virtual void Undo() = 0;
};
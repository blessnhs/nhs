#pragma once
 
#include <map>

/**
 * @brief 문자열 명령어 이름과 콜백 함수를 매핑하여 동적으로 호출하는 명령어 디스패처 클래스입니다.
 */
class GSCommand
{
public:
	/**
	 * @brief GSCommand 객체를 생성합니다.
	 */
	GSCommand(void);

	/**
	 * @brief GSCommand 객체를 소멸합니다.
	 */
	~GSCommand(void);

	typedef VOID (*Func)(std::string);

	/**
	 * @brief 지정한 명령어 이름에 실행할 콜백 함수를 등록합니다.
	 *
	 * @param Name 등록할 명령어 이름 문자열.
	 * @note 두 번째 인자로 전달된 Func 콜백 함수 포인터를 내부 맵에 저장하며, 동일 이름이 있으면 덮어씁니다.
	 */
	void AddCommand(std::string Name,Func);

	/**
	 * @brief 이름으로 등록된 명령어 콜백 함수를 찾아 인자와 함께 호출합니다.
	 *
	 * @param Name 호출할 명령어 이름 문자열.
	 * @param arg 콜백 함수에 전달할 인자 문자열.
	 * @note 등록된 함수 포인터가 NULL인 경우 아무 동작도 수행하지 않습니다.
	 */
	VOID Call(std::string Name,std::string arg);

protected:

	std::map<std::string,Func> command;
};


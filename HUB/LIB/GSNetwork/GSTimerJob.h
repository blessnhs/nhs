#pragma once

#include "GSObject.h"
#include "GSMemPool.h"


namespace GSFrames	{	namespace GSTimerJob	{

/**
 * @brief 타이머 큐에 등록되어 지정된 만료 시각에 콜백 함수를 실행하는 타이머 작업 기본 클래스입니다.
 */
class GSTimerJob : public GSNetwork::GSObject::GSObject 
{
public:
	/**
	 * @brief GSTimerJob 객체를 생성합니다.
	 */
	GSTimerJob(void);

	/**
	 * @brief GSTimerJob 객체를 소멸합니다.
	 */
	~GSTimerJob(void);

	/**
	 * @brief 타이머 작업의 만료 시각(틱 카운트)을 설정합니다.
	 *
	 * @param Time 설정할 만료 시각(GetTickCount 기준 밀리초 단위).
	 */
	VOID SetExpineTime(DWORD Time) { m_ExpineTime = Time; }

	/**
	 * @brief 타이머 작업에 설정된 만료 시각(틱 카운트)을 반환합니다.
	 *
	 * @return 설정된 만료 시각(밀리초 단위 DWORD 값).
	 */
	DWORD GetExpineTime() { return m_ExpineTime; }

protected:
	DWORD m_ExpineTime;

public:
	void (__stdcall *Func)(LPVOID Arg);

};

}	}
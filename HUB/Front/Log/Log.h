#pragma once

#include "GSLog.h"
#include "SingleTonHolder.h"

/**
 * @brief Front 서버 전용 파일 로깅을 제공하는 싱글톤 로그 클래스입니다.
 *
 * @note GSLog를 상속하며 LOG 및 BLOG 매크로를 통해 전역으로 로그를 기록합니다.
 */
class FrontLog : public GSLog , public Singleton<FrontLog>
{
public:
	/**
	 * @brief 지정한 파일명으로 FrontLog 인스턴스를 생성하고 파일 출력을 활성화합니다.
	 *
	 * @param filename 로그를 기록할 파일 경로 (기본값 "FrontLog.txt").
	 */
	FrontLog(char *filename = "FrontLog.txt");

	/**
	 * @brief FrontLog 인스턴스를 소멸합니다.
	 */
	~FrontLog(void);
};

#define LOG Singleton<FrontLog>::Instance()
#define BLOG LOG.Write
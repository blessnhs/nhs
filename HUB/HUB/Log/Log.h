#pragma once

#include "GSLog.h"
#include "SingleTonHolder.h"

/**
 * @brief GSLog를 상속하여 HUB 서버의 파일 로그 기록을 담당하는 싱글톤 로거 클래스입니다.
 */
class HubLog : public GSLog , public Singleton<HubLog>
{
public:
	/**
	 * @brief 지정한 로그 파일 이름으로 GSLog를 초기화하며 HubLog 인스턴스를 생성합니다.
	 *
	 * @param filename 로그를 기록할 파일 경로 문자열 (기본값: "HubLog.txt").
	 */
	HubLog(char *filename = "HubLog.txt");

	/**
	 * @brief HubLog 인스턴스를 소멸합니다.
	 */
	~HubLog(void);
};

#define LOG Singleton<HubLog>::Instance()
#define BLOG LOG.Write
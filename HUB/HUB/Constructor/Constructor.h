#pragma once

/**
 * @brief 크래시 핸들러 설치, HUB 서버·타이머 기동 및 콘솔 명령 루프를 실행하는 부트스트랩 클래스입니다.
 */
class HubConstructor
{
public:
	/**
	 * @brief 크래시 핸들러와 GSHub 서버, 콘텐츠 타이머를 초기화한 뒤 콘솔 명령 입력 루프를 실행합니다.
	 *
	 * @note SERVER.Initialize() 실패 시 std::runtime_error 예외를 던집니다.
	 */
	HubConstructor(void);

	/**
	 * @brief HubConstructor 인스턴스를 소멸합니다.
	 */
	~HubConstructor(void);
};


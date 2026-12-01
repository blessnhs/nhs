#pragma once

/**
 * @brief Front 서버 프로세스의 부트스트랩 초기화와 콘솔 명령어 루프를 구동하는 클래스입니다.
 */
class FrontConstructor
{
public:
	/**
	 * @brief 크래시 핸들러 설치, 네트워크 서버 초기화, HUB 프록시 생성 및 타이머 시작 후 콘솔 루프를 실행합니다.
	 *
	 * @note SERVER.Initialize()가 실패하면 std::runtime_error 예외를 던지며,
	 *       초기화 완료 후에는 표준 입력으로 FrontCommand를 반복 실행합니다.
	 */
	FrontConstructor(void);

	/**
	 * @brief FrontConstructor 인스턴스를 소멸합니다.
	 */
	~FrontConstructor(void);
};


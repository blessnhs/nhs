#pragma once

/**
 * @brief 비동기 요청 또는 쿼리 처리 완료 후 응답 데이터를 호출자에게 전달하는 콜백 인터페이스입니다.
 */
class IResponse
{
public:
	/**
	 * @brief 응답 콜백 인터페이스를 생성합니다.
	 */
	IResponse(void){}
	/**
	 * @brief 응답 콜백 인터페이스의 가상 소멸자입니다.
	 */
	virtual ~IResponse(void){}

	/**
	 * @brief 파생 클래스에서 비동기 응답 데이터를 처리하는 순수 가상 메서드입니다.
	 *
	 * @param Data 전달되는 응답 데이터 포인터.
	 */
	virtual VOID OnResponse(LPVOID Data) = 0;
};


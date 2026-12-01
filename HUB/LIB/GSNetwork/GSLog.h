#pragma once
#include <stdio.h>
#include <windows.h>
#include <iostream>

#define MAX_LOG_LEN  2048

using namespace std;

/**
 * @brief 서버 진단 메시지를 날짜별 로그 파일에 기록하고 설정에 따라 콘솔에도 출력하는 로거 클래스입니다.
 *
 * @note 내부 `CRITICAL_SECTION`으로 파일 열기 및 쓰기 구간을 보호하며, 날짜가 바뀔 때만 새 로그 파일을 엽니다.
 */
class GSLog
{
private:
	bool _display;

	CRITICAL_SECTION cs;
	HANDLE			handle_;
	string			_name;
	DWORD			_openDate;		// [LOCKFIX] 현재 열린 파일의 날짜 (yyyymmdd). 날짜가 바뀔 때만 다시 연다.

public:

	/**
	 * @brief 로그 파일 접미사 이름과 콘솔 출력 여부를 설정하고 동기화 객체를 초기화합니다.
	 *
	 * @param name 로그 파일명(`YYYY_M_D_<name>.txt`)에 포함될 식별 이름.
	 * @param display 파일 기록과 함께 콘솔(`printf`)에도 출력할지 여부. 기본값은 `false`입니다.
	 */
	GSLog(string name,bool display = false);


	/**
	 * @brief 오늘 날짜에 해당하는 로그 파일을 추가 쓰기(`FILE_APPEND_DATA`) 모드로 엽니다.
	 *
	 * @note 호출 전에 내부 `cs` 락을 보유한 상태여야 합니다. 이미 오늘 날짜의 파일이 열려 있으면 재사용하고, 날짜가 바뀌었으면 기존 핸들을 닫고 새로 엽니다.
	 */
	void Open();

	/**
	 * @brief 현재 열려 있는 로그 파일 핸들을 닫고 열린 날짜 정보를 초기화합니다.
	 */
	void Close();

	/**
	 * @brief 열린 로그 파일을 안전하게 닫고 내부 `CRITICAL_SECTION` 리소스를 해제합니다.
	 */
	~GSLog(void);


	/**
	 * @brief `printf` 형식 문자열과 가변 인수를 조합하여 타임스탬프 및 PID가 포함된 로그를 파일에 기록합니다.
	 *
	 * @param fmt `printf` 스타일의 서식 문자열. 뒤따르는 가변 인수는 `_vsnprintf_s`로 포맷됩니다.
	 * @return 파일 쓰기가 전체 바이트만큼 성공하면 `true`, 파일 열기 또는 쓰기에 실패하면 `false`.
	 * @note 문자열 포맷과 콘솔 출력은 락 외부에서 수행하고 파일 열기/쓰기 구간만 `cs`로 보호합니다. 메시지 본문은 `MAX_LOG_LEN`으로 잘립니다.
	 */
	bool			Write(const char* fmt, ...);
};

/**
 * @brief 서버 전역에서 공유하는 시스템 로그(`system`) 싱글톤 인스턴스를 반환합니다.
 *
 * @return 전역 `GSLog` 인스턴스에 대한 참조.
 */
extern GSLog &SYSLOG();




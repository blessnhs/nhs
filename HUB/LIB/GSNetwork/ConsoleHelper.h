#pragma once

#include <windows.h>

/**
 * @brief Windows 콘솔 화면 버퍼에 디버그 문자열을 출력하는 헬퍼 클래스입니다.
 */
class ConsoleHelper
{
public:
	/**
	 * @brief ConsoleHelper 객체를 생성합니다.
	 */
	ConsoleHelper() {}

	/**
	 * @brief ConsoleHelper 객체를 소멸합니다.
	 */
	~ConsoleHelper() {}

	/**
	 * @brief 콘솔 창 최상단 우측 정렬 위치에 디버그 문자열을 출력한 뒤 원래 커서 위치로 복원합니다.
	 *
	 * @param y 출력 행 위치 인자(현재 구현에서는 Y 좌표를 0으로 덮어써 최상단 행에 출력함).
	 * @param message 콘솔에 출력할 널 종료 디버그 문자열 포인터.
	 */
	static void DebugConsoleString(int y,char *message)
	{
		CONSOLE_SCREEN_BUFFER_INFO csbi;
		GetConsoleScreenBufferInfo(
			GetStdHandle(STD_OUTPUT_HANDLE),
			&csbi);

		int columns = csbi.srWindow.Right - csbi.srWindow.Left + 1;
		int rows = csbi.srWindow.Bottom - csbi.srWindow.Top + 1;

		COORD pos;
		pos.X = (SHORT)(columns - strlen(message));
		pos.Y = (csbi.dwCursorPosition.Y - rows > 0 ? csbi.dwCursorPosition.Y - rows : 0) + 1;

		pos.Y = 0;

		SetConsoleCursorPosition(GetStdHandle(STD_OUTPUT_HANDLE), pos);

		printf(message);

		pos.X = csbi.dwCursorPosition.X, pos.Y = csbi.dwCursorPosition.Y;
		SetConsoleCursorPosition(GetStdHandle(STD_OUTPUT_HANDLE), pos);
      

	}

};


#pragma once

namespace GSNetwork	{	namespace GSCrypt	{	

/**
 * @brief 선형 합동 키 갱신과 XOR 연산을 사용하는 바이트 스트림 암·복호화 유틸리티 클래스입니다.
 */
class GSCrypt
{
public:
	/**
	 * @brief 원본 바이트 버퍼를 암호화하여 대상 버퍼에 기록합니다.
	 *
	 * @param source 암호화할 원본 바이트 버퍼 포인터.
	 * @param destination 암호화된 결과를 저장할 대상 버퍼 포인터.
	 * @param length 암호화할 데이터 길이(바이트 단위).
	 * @return 암호화에 성공하면 TRUE, 포인터가 NULL이거나 길이가 0 이하이면 FALSE.
	 */
	static BOOL Encrypt(BYTE *source, BYTE *destination, DWORD length);

	/**
	 * @brief 암호화된 바이트 버퍼를 복호화하여 대상 버퍼에 기록합니다.
	 *
	 * @param source 복호화할 암호문 바이트 버퍼 포인터.
	 * @param destination 복호화된 평문을 저장할 대상 버퍼 포인터.
	 * @param length 복호화할 데이터 길이(바이트 단위).
	 * @return 복호화에 성공하면 TRUE, 포인터가 NULL이거나 길이가 0 이하이면 FALSE.
	 */
	static BOOL Decrypt(BYTE *source, BYTE *destination, DWORD length);
};

}	}
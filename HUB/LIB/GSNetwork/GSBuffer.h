#pragma once

namespace GSNetwork	{	namespace GSMemPool	{	namespace GSBUffer	{

/**
 * @brief 소유 바이트 배열과 읽기·쓰기 위치를 관리하는 바이너리 직렬화 버퍼입니다.
 *
 * @note 내부에서 경계 검사나 스레드 동기화를 수행하지 않으므로 호출자가 버퍼 할당 및 읽기·쓰기 범위를 보장해야 합니다.
 */
class GSBuffer // : public GSMemPool<GSBuffer>
{
public:
	/**
	 * @brief 빈 버퍼 포인터와 초기 길이·읽기 위치를 0으로 설정합니다.
	 */
	GSBuffer(void);

	/**
	 * @brief 버퍼가 소유한 바이트 배열을 해제합니다.
	 */
	~GSBuffer(void);

private:
	BYTE	*mBufferPointer;
	DWORD	mLength;
	DWORD   mPos;

public:

	/**
	 * @brief 지정 크기의 소유 버퍼를 할당하고 시작 주소를 반환합니다.
	 *
	 * @param Size 할당할 논리적 버퍼 크기(바이트).
	 * @return 새로 할당된 버퍼의 시작 주소.
	 * @note 실제로는 Size + 1 바이트를 할당하고 mLength를 Size로 설정합니다. 기존 버퍼는 해제하지 않습니다.
	 */
	BYTE*   AllocBuffer(INT Size);

	/**
	 * @brief 새 버퍼를 할당하고 입력 바이트 배열의 내용을 복사하여 저장합니다.
	 *
	 * @param buffer 복사할 원본 바이트 배열의 시작 주소.
	 * @param Size 복사할 데이터 크기(바이트).
	 * @return 항상 TRUE를 반환합니다.
	 * @note Size + 1 바이트를 새로 할당해 복사하고 mLength를 Size로 설정합니다. 기존 버퍼 해제나 mPos 초기화는 수행하지 않습니다.
	 */
	BOOL	SetBuffer(BYTE *buffer,INT Size);

	/**
	 * @brief 할당된 버퍼의 논리적 데이터 길이를 0으로 초기화합니다.
	 *
	 * @return 내부 버퍼가 할당되어 있으면 TRUE, 아직 할당되지 않았으면 FALSE를 반환합니다.
	 */
	BOOL	SetBuffer();

	/**
	 * @brief 소유 버퍼의 시작 주소를 반환합니다.
	 *
	 * @return 내부 바이트 버퍼의 시작 주소. 할당되지 않았으면 NULL을 반환합니다.
	 */
	BYTE	*GetBuffer();

	/**
	 * @brief 현재 읽기 위치에서 INT(32비트 정수) 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadInt32(INT *data);

	/**
	 * @brief 현재 읽기 위치에서 DWORD 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadDWORD(DWORD *data);

	/**
	 * @brief 현재 읽기 위치에서 DWORD_PTR 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadDWORD_PTR(DWORD_PTR *data);

	/**
	 * @brief 현재 읽기 위치에서 BYTE 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadByte(BYTE *data);

	/**
	 * @brief 현재 읽기 위치에서 지정 길이만큼 바이트 배열을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 바이트를 저장할 출력 버퍼.
	 * @param length 읽을 바이트 수.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadBytes(BYTE *data, DWORD length);

	/**
	 * @brief 현재 읽기 위치에서 FLOAT 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadFloat(FLOAT *data);

	/**
	 * @brief 현재 읽기 위치에서 INT64 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadInt64(INT64 *data);

	/**
	 * @brief 현재 읽기 위치에서 USHORT 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadUSHORT(USHORT *data);

	/**
	 * @brief 현재 읽기 위치에서 SHORT 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadSHORT(SHORT *data);

	/**
	 * @brief 현재 읽기 위치에서 BOOL 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 값을 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadBOOL(BOOL *data);

	/**
	 * @brief 현재 읽기 위치에서 WCHAR 값을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 문자를 저장할 출력 포인터.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadWCHAR(WCHAR *data);

	/**
	 * @brief 현재 읽기 위치에서 지정 개수의 WCHAR 문자열을 읽고 읽기 위치를 전진시킵니다.
	 *
	 * @param data 읽은 와이드 문자열을 저장할 출력 버퍼.
	 * @param length 읽을 WCHAR 문자 개수.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 실제 복사 크기는 length * sizeof(WCHAR) 바이트이며 경계 검사를 수행하지 않습니다.
	 */
	BOOL	ReadWCHARs(LPWSTR data, DWORD length);

	/**
	 * @brief INT(32비트 정수) 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 32비트 정수 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않으므로 사전에 충분한 공간을 할당해야 합니다.
	 */
	BOOL	WriteInt32(INT data);

	/**
	 * @brief DWORD 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 DWORD 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteDWORD(DWORD data);

	/**
	 * @brief DWORD_PTR 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 DWORD_PTR 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteDWORD_PTR(DWORD_PTR data);

	/**
	 * @brief BYTE 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 바이트 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteByte(BYTE data);

	/**
	 * @brief 지정 길이의 바이트 배열을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 기록할 원본 바이트 배열.
	 * @param length 기록할 바이트 수.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteBytes(BYTE *data, DWORD length);

	/**
	 * @brief FLOAT 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 부동소수점 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteFloat(FLOAT data);

	/**
	 * @brief INT64 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 64비트 정수 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteInt64(INT64 data);

	/**
	 * @brief USHORT 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 부호 없는 16비트 정수 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteUSHORT(USHORT data);

	/**
	 * @brief SHORT 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 부호 있는 16비트 정수 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteSHORT(SHORT data);

	/**
	 * @brief BOOL 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 불리언 값.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteBOOL(BOOL data);

	/**
	 * @brief WCHAR 값을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 버퍼에 기록할 와이드 문자.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 버퍼 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteWCHAR(WCHAR data);

	/**
	 * @brief 지정 개수의 WCHAR 문자열을 버퍼 끝에 기록하고 길이를 갱신합니다.
	 *
	 * @param data 기록할 원본 와이드 문자열 포인터.
	 * @param length 기록할 WCHAR 문자 개수.
	 * @return 항상 TRUE를 반환합니다.
	 * @note 실제 기록 크기는 length * sizeof(WCHAR) 바이트이며 용량 검사를 수행하지 않습니다.
	 */
	BOOL	WriteWCHARs(LPCWSTR data, DWORD length);

	/**
	 * @brief 현재 버퍼의 논리적 데이터 길이를 반환합니다.
	 *
	 * @return 현재 기록되거나 설정된 데이터 길이(바이트).
	 */
	DWORD	GetLength(VOID);
};

}	}	}

#define XBUFFER GSNetwork::GSMemPool::GSBUffer::GSBuffer
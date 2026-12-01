#pragma once



/**
 * @brief 소켓 수신 바이트를 원형(링) 구조로 누적하고 헤드/테일 위치로 소비량을 관리하는 동적 크기 버퍼입니다.
 *
 * @note 내부 동기화를 수행하지 않으므로 멀티스레드 환경에서는 외부 잠금으로 보호해야 합니다.
 */
class GSPacketBuffer
{
public:
	/**
	 * @brief 지정한 초기 용량의 원형 버퍼를 동적 할당하고 헤드·테일 위치를 0으로 초기화합니다.
	 *
	 * @param dwBufferSize 할당할 초기 버퍼 크기(바이트). 기본값은 16384입니다.
	 */
	GSPacketBuffer(DWORD dwBufferSize=16384);
	/**
	 * @brief 동적 할당된 내부 버퍼 메모리를 해제합니다.
	 */
	~GSPacketBuffer();
	 
	 /**
	  * @brief 입력 데이터를 버퍼 끝(테일)에 순환 방식으로 추가합니다.
	  *
	  * @param pData 버퍼에 복사할 입력 바이트 배열 포인터.
	  * @param length 추가할 바이트 길이.
	  * @return 데이터 추가에 성공하면 `true`, `pData`가 `nullptr`이거나 `length`가 현재 `m_dwBufferSize`를 초과하면 `false`.
	  * @note 남은 공간이 부족하면 `IsOverflow(length)`가 해소될 때까지 `ReSize()`로 용량을 2배씩 확장합니다.
	  */
	 bool PutData(char* pData, DWORD length);	// Input to BufferQueue Received Data from Socket
	 /**
	  * @brief 현재 헤드 위치부터 지정한 길이만큼의 데이터를 호출자 버퍼로 복사합니다.
	  *
	  * @param pData 복사된 데이터를 받을 출력 버퍼 포인터.
	  * @param length 읽어올 바이트 길이.
	  * @return 복사에 성공하면 `true`, `pData`가 `nullptr`이거나 `length`가 유효 데이터 길이를 초과하면 `false`.
	  * @note 읽기 위치(`m_dwHeadPos`)는 이동하지 않습니다. 데이터를 소비하려면 `MoveHeadPos()`를 별도로 호출해야 합니다.
	  */
	 bool GetData(char* pData, DWORD length);	// Output Data from BufferQueue. length is requesting data size
	 /**
	  * @brief 현재 버퍼에 저장되어 있는 유효 데이터의 바이트 길이를 반환합니다.
	  *
	  * @return 헤드와 테일 사이의 유효 데이터 길이(바이트).
	  */
	 DWORD GetValidDataLength();				// Get Length of Valid Data from BufferQueue 
	 /**
	  * @brief 지정한 길이만큼 읽기 위치(`m_dwHeadPos`)를 원형으로 전진시켜 데이터를 소비합니다.
	  *
	  * @param length 전진시킬 바이트 길이.
	  * @note `length`가 현재 유효 데이터 길이를 초과하면 유효 데이터 길이로 클램핑됩니다.
	  */
	 void MoveHeadPos(DWORD length);			// Data Current Head Pointer move an extent of length (for Data Delete)
	 /**
	  * @brief 기존 유효 데이터를 보존하면서 내부 버퍼 용량을 현재 크기의 2배로 확장합니다.
	  *
	  * @note 테일이 헤드보다 앞에 래핑되어 있는 경우 앞쪽 구간을 새 확장 영역으로 이어 붙여 순서를 유지합니다.
	  */
	 void ReSize();							// Resize BufferQueue for BufferQueue overflow
	 /**
	  * @brief 헤드와 테일 위치를 모두 0으로 초기화하여 버퍼를 비웁니다.
	  */
	 void SetInit() { m_dwHeadPos=0; m_dwTailPos=0;};
	 /**
	  * @brief 지정한 길이를 추가할 때 현재 버퍼의 여유 공간을 초과하는지 판별합니다.
	  *
	  * @param length 추가하려는 데이터의 바이트 길이.
	  * @return `length`가 남은 공간(`m_dwBufferSize - GetValidDataLength()`) 이상이면 `true`, 아니면 `false`.
	  */
	 bool IsOverflow(DWORD length);			// Estimation of Buffersize overflow
	 /**
	  * @brief 현재 읽기 위치(헤드 오프셋)를 반환합니다.
	  *
	  * @return 0 기반 헤드 바이트 오프셋.
	  */
	 DWORD GetHeadPos() { return m_dwHeadPos;};
	 /**
	  * @brief 현재 쓰기 위치(테일 오프셋)를 반환합니다.
	  *
	  * @return 0 기반 테일 바이트 오프셋.
	  */
	 DWORD GetTailPos() { return m_dwTailPos;};

private:
	char* m_pBuffer;
	DWORD m_dwBufferSize;
	DWORD m_dwHeadPos;
	DWORD m_dwTailPos;
};


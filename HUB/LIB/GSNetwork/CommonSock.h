#pragma once

#include "PacketBuffer.h"


// packet wrap parity bytes
const BYTE _PACKET_START1		= 0x55;
const BYTE _PACKET_START2		= 0xBB;
const BYTE _PACKET_END1			= 0x55;
const BYTE _PACKET_END2			= 0xBB;

#define _PACKET_MTU					4096	// Max Packet Size...

class CSockAdmin;
/**
 * @brief 시작/종료 패리티 바이트(0x55, 0xBB)로 감싸진 패킷 스트림을 버퍼링하고 파싱하는 공통 소켓 기반 클래스입니다.
 */
class CCommonSock
{
public:
	/**
	 * @brief CCommonSock 객체를 생성하고 관리자 포인터(NULL) 및 최대 읽기 크기(8192)를 초기화합니다.
	 */
	CCommonSock() {m_pAdmin=NULL;m_dwReadSize=8192;};

	/**
	 * @brief CCommonSock 객체를 소멸합니다.
	 */
	virtual ~CCommonSock() {};
	
	/**
	 * @brief 소켓 유형 코드를 설정합니다.
	 *
	 * @param Type 설정할 소켓 유형 바이트 값.
	 */
	VOID SetType(BYTE Type) { m_dwType = Type; }

	/**
	 * @brief 현재 설정된 소켓 유형 코드를 반환합니다.
	 *
	 * @return 설정된 소켓 유형 바이트 값.
	 */
	BYTE GetType() { return m_dwType; }

	/**
	 * @brief 수신된 원시 데이터를 내부 패킷 버퍼에 적재하고 완성된 패킷을 모두 추출하여 Process로 전달합니다.
	 *
	 * @param pData 수신된 데이터 버퍼 포인터.
	 * @param dwbytes 수신된 데이터 길이(바이트 단위).
	 */
	void ReceivedData(char* pData, DWORD dwbytes);

	/**
	 * @brief 내부 패킷 버퍼에서 시작·종료 패리티 바이트가 일치하는 완전한 패킷 본문 하나를 추출합니다.
	 *
	 * @param pGetBuff 추출된 패킷 본문을 복사할 출력 버퍼 포인터.
	 * @param dwGetBytes 추출된 패킷 본문의 바이트 길이를 반환받을 참조 변수.
	 * @return 완전한 패킷을 성공적으로 추출하면 true, 데이터가 부족하거나 패킷 래핑 오류가 있으면 false.
	 * @note 성공 시 헤더(2), 길이(2), 종료(2)를 포함한 6 + dwGetBytes만큼 버퍼 헤드를 이동합니다.
	 */
	bool PullOutCore(char* pGetBuff, DWORD &dwGetBytes);

	/**
	 * @brief 추출된 단일 패킷 본문을 처리하기 위해 파생 클래스에서 재정의하는 가상 콜백 함수입니다.
	 *
	 * @param pGetBuff 추출된 패킷 본문 버퍼 포인터.
	 */
	virtual VOID Process(LPVOID pGetBuff){};

	WORD			m_wSid;
	BYTE			m_dwType;
	GSPacketBuffer	m_CommonPacketBuffer;
	DWORD			m_dwReadSize;
	CSockAdmin*		m_pAdmin;
};
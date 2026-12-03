#pragma once

#include "GSSocketTCP.h"

namespace GSNetwork	{ namespace GSSocket	{	namespace GSPacket	{	namespace GSPacketTCP	{

/**
 * @brief TCP 바이트 스트림에서 프레임을 조립하고 압축 옵션을 포함한 송신 프레임을 구성합니다.
 */
class GSPacketTCP : public GSNetwork::GSSocket::GSSocketTCP::GSSocketTCP, public GSNetwork::GSSocket::GSPacket::GSPacket
{
public:
	/**
	 * @brief TCP 패킷 처리기를 생성하고 소켓 유형을 SOCKET_TCP로 설정합니다.
	 */
	GSPacketTCP(void);

	/**
	 * @brief TCP 패킷 처리기를 소멸합니다.
	 */
	virtual ~GSPacketTCP(void);

	/**
	 * @brief 패킷 조립 상태와 기반 TCP 소켓을 초기화합니다.
	 *
	 * @return 기반 TCP 소켓 초기화에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL	Initialize(VOID);

	/**
	 * @brief 패킷 조립 상태, 대기 패킷 큐 및 기반 TCP 소켓을 정리합니다.
	 *
	 * @return 기반 TCP 소켓 종료에 성공하면 TRUE, 이미 닫혀 있었으면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 서버 빌드의 m_PacketList를 안전하게 드레인합니다.
	 */
	BOOL	Termination(VOID);
	
	/**
	 * @brief IOCP로 수신한 바이트를 TCP 프레임 조립 버퍼에 추가합니다.
	 *
	 * @param readLength 이번 수신 완료에서 전달받은 바이트 길이.
	 * @return 조립 버퍼로 복사에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync)을 획득한 뒤 ReadPacketLocked()를 호출합니다.
	 */
	BOOL	ReadPacket(DWORD readLength);
	BOOL EnsureAssemblyCapacity(DWORD additional);

	/**
	 * @brief WSAEventSelect 경로에서 TCP 수신 데이터를 읽어 프레임 조립 버퍼에 추가합니다.
	 *
	 * @return 수신 및 버퍼 누적에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL	ReadPacketForEventSelect();
			
	//BOOL    SendPacking(LPVOID Packet,DWORD Size);
	//BOOL	Send(LPVOID Packet,DWORD Size);
	/**
	 * @brief 페이로드 크기에 따라 압축 여부를 자동 선택하여 TCP 프레임을 송신합니다.
	 *
	 * @param MainProtocol 메인 프로토콜 ID.
	 * @param SubProtocol 서브 프로토콜 ID.
	 * @param Packet 전송할 페이로드 버퍼.
	 * @param PayloadSize 페이로드 크기(바이트).
	 * @param Reserve2 헤더에 기록할 8바이트 예약 필드.
	 * @return 송신 등록에 성공하면 TRUE, Packet이 null이거나 송신에 실패하면 FALSE를 반환합니다.
	 * @note PayloadSize가 760바이트를 초과하면 WritePacketCompress(), 이하이면 WritePacketNoneCompress()로 위임합니다.
	 */
	BOOL	WritePacket(WORD MainProtocol,WORD SubProtocol, const BYTE *Packet, DWORD PayloadSize, long long Reserve2);

	/**
	 * @brief 페이로드를 gzip으로 압축하여 TCP 프레임으로 송신합니다.
	 *
	 * @param MainProtocol 메인 프로토콜 ID.
	 * @param SubProtocol 서브 프로토콜 ID.
	 * @param Packet 압축할 원본 페이로드 버퍼.
	 * @param PayloadSize 원본 페이로드 크기(바이트).
	 * @param Reserve2 헤더에 기록할 8바이트 예약 필드 (기본값: 0).
	 * @return 압축과 송신 등록에 성공하면 TRUE, Packet이 null이거나 송신에 실패하면 FALSE를 반환합니다.
	 * @note gzip 압축과 프레임 조립은 소켓 락 밖에서 수행하고 실제 송신 제출 구간만 잠급니다.
	 */
	BOOL	WritePacketCompress(WORD MainProtocol, WORD SubProtocol, const BYTE* Packet, DWORD PayloadSize,long long Reserve2 = 0);

	/**
	 * @brief 페이로드를 압축하지 않고 TCP 프레임으로 송신합니다.
	 *
	 * @param MainProtocol 메인 프로토콜 ID.
	 * @param SubProtocol 서브 프로토콜 ID.
	 * @param Packet 전송할 페이로드 버퍼.
	 * @param PayloadSize 페이로드 크기(바이트).
	 * @param Reserve2 헤더에 기록할 8바이트 예약 필드 (기본값: 0).
	 * @return 송신 등록에 성공하면 TRUE, Packet이 null이거나 송신에 실패하면 FALSE를 반환합니다.
	 */
	BOOL	WritePacketNoneCompress(WORD MainProtocol, WORD SubProtocol, const BYTE* Packet, DWORD PayloadSize, long long Reserve2 = 0);

	/**
	 * @brief 전달받은 압축 플래그와 페이로드를 재압축 없이 그대로 TCP 프레임으로 중계합니다.
	 *
	 * @param MainProtocol 메인 프로토콜 ID.
	 * @param SubProtocol 서브 프로토콜 ID.
	 * @param Compress 헤더의 압축 여부 플래그(Reserve1)에 기록할 값.
	 * @param Packet 중계할 페이로드 버퍼.
	 * @param PayloadSize 페이로드 크기(바이트).
	 * @param Reserve2 헤더에 기록할 8바이트 예약 필드 (기본값: 0).
	 * @return 송신 등록에 성공하면 TRUE, Packet이 null이거나 송신에 실패하면 FALSE를 반환합니다.
	 */
	BOOL	RelayPacket(WORD MainProtocol, WORD SubProtocol, BOOL Compress,const BYTE* Packet, DWORD PayloadSize, long long Reserve2 = 0);

	/**
	 * @brief TCP 송신 완료에 대한 패킷 계층의 후처리 훅입니다.
	 *
	 * @return 항상 TRUE를 반환합니다.
	 */
	BOOL	WriteComplete(VOID);

	// [LOCKFIX] 헤더 없이 원시 바이트 송신. 데이터를 힙에 복사하고 송신 큐에 등록해서 완료 시점까지 버퍼를 유지한다.
	/**
	 * @brief 프로토콜 헤더를 붙이지 않고 지정 바이트 배열을 그대로 TCP 송신합니다.
	 *
	 * @param Data 송신할 원시 바이트 버퍼.
	 * @param Length 송신할 바이트 길이 (1 이상).
	 * @return 송신 등록에 성공하면 TRUE, 인자가 유효하지 않거나 송신 실패 시 FALSE를 반환합니다.
	 * @note 데이터를 소유 힙 버퍼에 복사하여 I/O 완료 시점까지 메모리를 유지합니다.
	 */
	BOOL	WriteRaw(const BYTE* Data, DWORD Length);

	/**
	 * @brief 조립 버퍼에서 완성된 TCP 프레임 1건을 파싱해 m_PacketList에 적재합니다.
	 *
	 * @return 완성된 프레임 1건을 추출했으면 TRUE, 데이터가 부족하거나 헤더가 비정상이면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 GetPacketLocked()를 호출합니다.
	 */
	BOOL	GetPacket();

	/**
	 * @brief 수신 데이터를 조립 버퍼에 누적한 뒤 완성된 모든 TCP 프레임을 패킷 큐에 적재합니다.
	 *
	 * @param dataLength 이번 IOCP 완료에서 수신한 바이트 길이.
	 * @note 소켓당 진행 중인 WSARecv가 1개뿐인 전제하에 소켓 락 없이 ReadPacketLocked()와 GetPacketLocked()를 호출합니다.
	 */
	VOID	MakePacket(DWORD &dataLength);

	/**
	 * @brief TCP 패킷 파싱 후 파생 클래스가 메시지를 생성할 수 있는 가상 훅입니다.
	 *
	 * @param Mainprotocol 파싱된 메인 프로토콜 ID.
	 * @param Subprotocol 파싱된 서브 프로토콜 ID.
	 * @param dataLength 파싱된 페이로드 길이(바이트).
	 * @note 기본 구현은 아무 작업도 수행하지 않습니다.
	 */
	virtual VOID MakeMsg(WORD Mainprotocol, WORD Subprotocol,DWORD dataLength);

	BOOL m_UseCompress;
	DWORD m_SequenceNum;

private:
	// [LOCKFIX] 조립이 끝난 버퍼를 송신 큐에 넣고 WSASend (이 구간만 락)
	/**
	 * @brief 조립이 끝난 송신 버퍼의 소유권을 받아 시퀀스 번호를 기록하고 기반 TCP 소켓으로 제출합니다.
	 *
	 * @param SendBuff new[]로 할당된 송신 프레임 버퍼 (소유권이 이전됨).
	 * @param PacketLength 전체 송신 프레임 길이(바이트).
	 * @return 송신 제출에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 시퀀스 번호 기록과 WriteOwned() 호출을 수행합니다.
	 */
	BOOL	SendBuiltPacket(BYTE* SendBuff, DWORD PacketLength);

private:
	/**
	 * @brief 수신 바이트를 조립 버퍼에 추가하며 공간이 부족하면 버퍼를 동적 확장합니다.
	 *
	 * @param readLength 이번 수신으로 전달받은 바이트 길이.
	 * @return 조립 버퍼 복사에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 호출자가 동일 소켓의 수신 경로 직렬화를 보장해야 합니다.
	 */
	BOOL ReadPacketLocked(DWORD readLength);

	/**
	 * @brief 조립 버퍼 선두에서 완성된 TCP 프레임 1건을 검증·복호(필요 시 gzip 해제)하여 m_PacketList에 넣습니다.
	 *
	 * @return 패킷 1건을 파싱해 큐에 넣었으면 TRUE, 미완성이거나 크기가 비정상이면 FALSE를 반환합니다.
	 * @note 호출자가 동일 소켓의 수신 경로 직렬화를 보장해야 합니다. 압축 플래그가 1이고 m_UseCompress가 TRUE이면 gzip 해제를 수행합니다.
	 */
	BOOL GetPacketLocked();

};

}	}	}	}

#define GSPACKETTCP GSNetwork::GSSocket::GSPacket::GSPacketTCP::GSPacketTCP 
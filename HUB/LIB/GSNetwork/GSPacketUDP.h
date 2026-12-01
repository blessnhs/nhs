#pragma once

#include "GSSocketUDP.h"

namespace GSNetwork	{ namespace GSSocket	{	namespace GSPacket	{	namespace GSPacketUDP	{

/**
 * @brief UDP 데이터그램 단위로 헤더를 검증하고 프로토콜과 페이로드를 추출하거나 송신 프레임을 구성합니다.
 */
class GSPacketUDP : public GSNetwork::GSSocket::GSSocketUDP::GSSocketUDP , public GSNetwork::GSSocket::GSPacket::GSPacket
{
public:
	/**
	 * @brief UDP 패킷 처리기를 생성하고 소켓 유형을 SOCKET_UDP로 설정합니다.
	 */
	GSPacketUDP(void);

	/**
	 * @brief UDP 패킷 처리기를 소멸합니다.
	 */
	virtual ~GSPacketUDP(void);

	/**
	 * @brief 패킷 조립 상태와 기반 UDP 소켓을 초기화합니다.
	 *
	 * @return 기반 UDP 소켓 초기화에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL	Initialize(VOID);

	/**
	 * @brief UDP 패킷 상태, 대기 패킷 큐 및 기반 UDP 소켓 자원을 정리합니다.
	 *
	 * @return 기반 UDP 소켓 종료에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 서버 빌드의 m_PacketList를 안전하게 드레인합니다.
	 */
	BOOL	Termination(VOID);

	/**
	 * @brief IOCP에서 완료된 데이터그램과 송신자 주소 정보를 내부 패킷 버퍼로 복사합니다.
	 *
	 * @param remoteAddress 송신자 IPv4 주소 문자열(스레드 로컬 버퍼)을 받을 출력 포인터 참조.
	 * @param remotePort 송신자 UDP 포트 번호를 받을 출력 참조.
	 * @param readLength 이번 IOCP 완료에서 수신한 데이터그램 바이트 길이.
	 * @return 데이터그램 복사와 잔여 길이 설정에 성공하면 TRUE, 실패하면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL	ReadFromPacketForIocp(LPSTR& remoteAddress, USHORT &remotePort, DWORD readLength);

	/**
	 * @brief WSAEventSelect 경로에서 데이터그램 한 건을 수신해 내부 패킷 버퍼에 저장합니다.
	 *
	 * @param remoteAddress 송신자 IPv4 주소 문자열을 기록할 호출자 버퍼 (최소 INET_ADDRSTRLEN 크기).
	 * @param remotePort 송신자 UDP 포트 번호를 받을 출력 참조.
	 * @return 일반 데이터그램 수신 및 저장에 성공하면 TRUE, 실패하거나 ACK 패킷이면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL	ReadFromPacketForEventSelect(LPSTR remoteAddress, USHORT &remotePort);

	/**
	 * @brief UDP 길이·프로토콜·시퀀스 헤더를 작성한 뒤 원격 주소로 데이터그램을 송신합니다.
	 *
	 * @param remoteAddress 수신 대상 원격 IPv4 주소 문자열.
	 * @param remotePort 수신 대상 원격 UDP 포트 번호.
	 * @param MainProtocol 메인 프로토콜 ID.
	 * @param SubProtocol 서브 프로토콜 ID.
	 * @param packet 전송할 페이로드 버퍼.
	 * @param packetLength 페이로드 크기(바이트).
	 * @return 송신 등록에 성공하면 TRUE, packet이 null이거나 전체 길이가 MAX_BUFFER_LENGTH·MAXWORD를 초과하거나 송신 실패 시 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 10바이트 헤더(길이 2B + 메인 2B + 서브 2B + 순번 4B)를 구성해 WriteTo2()로 전송합니다.
	 */
	BOOL	WriteToPacket(LPCSTR remoteAddress, USHORT remotePort, WORD MainProtocol, WORD SubProtocol,const BYTE *packet, WORD packetLength);

	/**
	 * @brief UDP 송신 완료에 대한 패킷 계층의 후처리 훅입니다.
	 *
	 * @return 항상 TRUE를 반환합니다.
	 */
	BOOL	WriteComplete(VOID);

	/**
	 * @brief 완료된 UDP 데이터그램을 검증하고 정상 페이로드를 m_PacketList에 적재합니다.
	 *
	 * @param dwDataLength 이번 IOCP 수신 완료로 전달받은 데이터그램 길이(바이트).
	 * @note 소켓 락(CThreadSync) 아래에서 동작합니다. 복사 또는 헤더 검증에 실패하면 InvalidDatagrams를 증가시키고, 성공 시 XDATA를 큐에 넣은 뒤 MakeMsg()를 호출합니다.
	 */
	VOID	MakePacket(DWORD dwDataLength);

	/**
	 * @brief 정상 UDP 데이터그램 파싱 후 호출되는 선택적 메시지 처리 훅입니다.
	 *
	 * @param Mainprotocol 파싱된 메인 프로토콜 ID.
	 * @param Subprotocol 파싱된 서브 프로토콜 ID.
	 * @param dataLength 파싱된 페이로드 길이(바이트).
	 * @note 기본 구현은 아무 작업도 수행하지 않습니다.
	 */
	virtual VOID MakeMsg(WORD Mainprotocol, WORD Subprotocol,DWORD dataLength) {};

	/**
	 * @brief UDP 수신 이력 벡터 상태를 초기화합니다.
	 *
	 * @return 항상 TRUE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 m_LastReadPacketInfoVectorForUdp를 비웁니다.
	 */
	BOOL	ResetUdp(VOID);

	/**
	 * @brief 내부 패킷 버퍼의 현재 데이터그램을 소비하고 헤더 정보와 페이로드를 출력 버퍼에 복사합니다.
	 *
	 * @param remoteAddress 원격 IPv4 주소 문자열 (현재 구현에서는 출력에 사용하지 않음).
	 * @param remotePort 원격 UDP 포트 번호 (현재 구현에서는 출력에 사용하지 않음).
	 * @param MainProtocol 추출된 메인 프로토콜 ID를 저장할 출력 참조.
	 * @param SubProtocol 추출된 서브 프로토콜 ID를 저장할 출력 참조.
	 * @param packet 추출된 페이로드를 복사받을 출력 버퍼.
	 * @param dataLength 복사된 페이로드 길이(바이트)를 저장할 출력 참조.
	 * @return packet이 유효하고 헤더 검증 및 복사에 성공하면 TRUE, 아니면 FALSE를 반환합니다.
	 * @note 소켓 락(CThreadSync) 아래에서 실행됩니다.
	 */
	BOOL	GetPacket(LPSTR remoteAddress, USHORT remotePort, WORD &MainProtocol, WORD &SubProtocol,BYTE *packet, DWORD &dataLength);

private:
	/**
	 * @brief 현재 데이터그램을 소비하며 선언 길이를 검증하고 프로토콜 ID와 페이로드 길이를 추출합니다.
	 *
	 * @param mainProtocol 추출된 메인 프로토콜 ID를 저장할 출력 참조.
	 * @param subProtocol 추출된 서브 프로토콜 ID를 저장할 출력 참조.
	 * @param payloadLength 10바이트 헤더를 제외한 페이로드 길이를 저장할 출력 참조.
	 * @return 수신 길이가 헤더 크기 이상이고 헤더의 선언 길이와 일치하면 TRUE, 아니면 InvalidDatagrams를 증가시키고 FALSE를 반환합니다.
	 */
	BOOL ReadDatagramHeader(WORD& mainProtocol, WORD& subProtocol, DWORD& payloadLength);
};

}	}	}	}
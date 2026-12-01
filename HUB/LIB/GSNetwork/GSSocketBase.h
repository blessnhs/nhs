#pragma once

#include <memory>
#include <type_traits>

class GSClient;

/**
 * @brief IOCP 중첩 I/O 완료 통지의 작업 종류를 구분하는 열거형입니다.
 */
enum IO_TYPE
{
	IO_ACCEPT,
	IO_READ,
	IO_WRITE,
	IO_UDP_READ
};

/**
 * @brief IOCP가 사용하는 OVERLAPPED 접두부와 작업 종류, 클라이언트 ID 및 완료 시점까지 유지되는 I/O 데이터를 보관합니다.
 *
 * @note IOCP 포인터 변환 안전성을 위해 standard-layout 구조를 유지해야 합니다.
 */
typedef struct _OVERLAPPED_EX
{
	/**
	 * @brief OVERLAPPED 구조체를 0으로 초기화하고 객체 ID와 송신 버퍼 포인터를 비워 둡니다.
	 */
	_OVERLAPPED_EX()
	{
		memset(&Overlapped, 0, sizeof(OVERLAPPED));
		ObjectId = 0;
		SendBuffer = nullptr;
	}

	/**
	 * @brief 컨텍스트가 소유한 송신 버퍼(SendBuffer) 배열을 해제합니다.
	 */
	~_OVERLAPPED_EX()
	{
		delete[] SendBuffer;
	}

	_OVERLAPPED_EX(const _OVERLAPPED_EX&) = delete;
	_OVERLAPPED_EX& operator=(const _OVERLAPPED_EX&) = delete;

	OVERLAPPED	Overlapped;
	IO_TYPE		IoType;
	int			ObjectId;
	BYTE*       SendBuffer;
	SOCKADDR_IN SendAddress{};
	int ReceiveAddressLength = sizeof(SOCKADDR_IN);
	DWORD ReceiveFlags = 0;
} OVERLAPPED_EX;
static_assert(std::is_standard_layout<OVERLAPPED_EX>::value, "IOCP requires a stable OVERLAPPED prefix");

/**
 * @brief 레거시 송신 큐에서 사용하는 소유 송신 버퍼와 원격 주소·시각 메타데이터를 보관합니다.
 */
class WRITE_PACKET_INFO
{
public:
	/**
	 * @brief 레거시 송신 버퍼 포인터, 데이터 길이 및 시각 정보를 0으로 초기화합니다.
	 */
	WRITE_PACKET_INFO() { Data = NULL;  DataLength = 0;  Time = 0; }

	/**
	 * @brief 레거시 송신 큐 항목이 소유한 Data 배열을 해제합니다.
	 */
	virtual ~WRITE_PACKET_INFO() 
	{
		if (Data != NULL)
			delete[] Data;

		Data = NULL;
	}

	BYTE	*Data;
	DWORD	DataLength;

	VOID	*Object;

	CHAR	RemoteAddress[14];
	USHORT	RemotePort;
	DWORD	PacketNumber;

	DWORD   Time;

};

/**
 * @brief 클라이언트 모듈 수신 큐에서 사용하는 고정 크기 수신 버퍼와 패킷 메타데이터를 보관합니다.
 */
class READ_PACKET_INFO
{
public:
	/**
	 * @brief 수신 큐 항목을 생성합니다.
	 */
	READ_PACKET_INFO(){}

	/**
	 * @brief 수신 큐 항목을 소멸합니다.
	 */
	virtual ~READ_PACKET_INFO() {}

	BYTE	Data[MAX_BUFFER_LENGTH];
	DWORD	DataLength;
	DWORD   Protocol;

	VOID	*Object;

	CHAR	RemoteAddress[14];
	USHORT	RemotePort;
	DWORD	PacketNumber;

};

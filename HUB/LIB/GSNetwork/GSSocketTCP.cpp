#include "StdAfx.h"
#include "GSSocketTCP.h"
#include "zip.h"
#include "lzf.h"

namespace GSNetwork	{ namespace GSSocket	{	namespace GSSocketTCP	{

GSSocketTCP::GSSocketTCP(void)
{
}

GSSocketTCP::~GSSocketTCP(void)
{
	
}


BOOL GSSocketTCP::Initialize(VOID)
{
	return TRUE;
}

BOOL GSSocketTCP::Termination(VOID)
{
	return GSSocket::Termination();
}

BOOL GSSocketTCP::GetPeerInfo(LPSTR szAddr, unsigned short &usPort)
{
	struct sockaddr_in addr;
	int addrsize = sizeof(sockaddr_in);
	memset((void *)&addr, 0, addrsize);
	int nResult = getpeername(m_Socket, (sockaddr*)&addr, &addrsize);
	if (nResult == SOCKET_ERROR)
	{
		auto error = GetLastError();
		return false;
	}
	if (szAddr != NULL) {
		inet_ntop(AF_INET, &addr.sin_addr, szAddr, INET_ADDRSTRLEN);
		usPort = ntohs(addr.sin_port);
	}
	return TRUE;
}

BOOL GSSocketTCP::CreateTcpSocket(VOID)
{
	CThreadSync Sync(*this);

	if (m_Socket)
		return FALSE;

	m_Socket	= WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, NULL, 0, WSA_FLAG_OVERLAPPED);
	
	if (m_Socket == INVALID_SOCKET)
		return FALSE;

	// Nagle 끔: 영상 릴레이(카메라→Front→HUB→Front→시청자) 각 구간에서 작은 패킷/마지막 조각이
	// 지연 ACK(최대 200ms)를 기다리며 묶이는 것을 막는다. (Front→HUB 처럼 이 소켓으로 connect 하는 쪽에 적용)
	BOOL NoDelay = TRUE;
	setsockopt(m_Socket, IPPROTO_TCP, TCP_NODELAY, (const char FAR *)&NoDelay, sizeof(NoDelay));
	return TRUE;
}

BOOL GSSocketTCP::InitializeReadForIocp(VOID)
{
	CThreadSync Sync(*this);

	if (!m_Socket)
		return FALSE;

	WSABUF	WsaBuf;
	DWORD	ReadBytes	= 0;
	DWORD	ReadFlag	= 0;

	WsaBuf.buf			= (CHAR*)m_ReceiveBuffer;
	WsaBuf.len			= MAX_BUFFER_LENGTH;

	OVERLAPPED_EX* m_Read_OLP = new OVERLAPPED_EX;
	m_OLP_REMAIN_COUNT_REC.fetch_add(1);
	m_Read_OLP->IoType = IO_READ;
	m_Read_OLP->ObjectId = m_ClientId;

	INT		ReturnValue = WSARecv(m_Socket,
		&WsaBuf,
		1,
		&ReadBytes,
		&ReadFlag,
		&m_Read_OLP->Overlapped,
		NULL);


	if (ReadBytes > MAX_BUFFER_LENGTH)
		SYSLOG().Write("wsa recv size over!!\n");

	const int error = ReturnValue == SOCKET_ERROR ? WSAGetLastError() : 0;
	if (ReturnValue == SOCKET_ERROR && error != WSA_IO_PENDING)
	{
		SYSLOG().Write("[IOCP/TCP read] Submission failed client=%d wsa=%d\n", m_ClientId, error);
		m_OLP_REMAIN_COUNT_REC.fetch_sub(1);
		delete m_Read_OLP;
		Termination();

		return FALSE;
	}

	return TRUE;
}

BOOL			GSSocketTCP::ReadForIocp(BYTE* PacketBuffer, DWORD DataLength,DWORD RemainLength,DWORD MaxPacketBufferSize)
{
	//m_Buffer 이번에 읽은 버퍼
	//m_PacketBuffer 누적 버퍼


	// [LOCKFIX2] 락 제거: 소켓마다 진행 중인 WSARecv는 1개뿐이라 m_ReceiveBuffer는 이 완료를 처리하는 워커만 접근한다.
	// m_Socket 확인은 정보용(핸들로 I/O를 걸지 않음)이라 락 없이 읽어도 된다.

	if (!m_Socket)
		return FALSE;

	if (!PacketBuffer || DataLength <= 0)
		return FALSE;

	if(RemainLength + DataLength >= MaxPacketBufferSize)
		return FALSE;

	memcpy(PacketBuffer + RemainLength, m_ReceiveBuffer, DataLength);

	return TRUE;
}

BOOL			GSSocketTCP::ReadForEventSelect(BYTE *Data, DWORD &DataLength)
{
	CThreadSync Sync(*this);

	if (!m_Socket)
		return FALSE;

	if (!Data)
		return FALSE;

	if (!m_Socket)
		return FALSE;

	WSABUF	WsaBuf;
	DWORD	ReadBytes	= 0;
	DWORD	ReadFlag	= 0;

	WsaBuf.buf			= (CHAR*)m_ReceiveBuffer;
	WsaBuf.len			= MAX_BUFFER_LENGTH;

	m_OLP_REMAIN_COUNT_REC.fetch_add(1);

	OVERLAPPED_EX* m_Read_OLP = new OVERLAPPED_EX;
	m_Read_OLP->IoType = IO_READ;
	m_Read_OLP->ObjectId = m_ClientId;

	INT		ReturnValue = WSARecv(m_Socket,
		&WsaBuf,
		1,
		&ReadBytes,
		&ReadFlag,
		&m_Read_OLP->Overlapped,
		NULL);

	if (ReturnValue == SOCKET_ERROR && WSAGetLastError() != WSA_IO_PENDING && WSAGetLastError() != WSAEWOULDBLOCK)
	{
		m_OLP_REMAIN_COUNT_REC.fetch_sub(1);
		Termination();

		return FALSE;
	}

	memcpy(Data, m_ReceiveBuffer, ReadBytes);
	DataLength = ReadBytes;

	return TRUE;

}

// [LOCKFIX] BOOL 하나를 읽고 쓰는 데 락은 과함 -> Interlocked
VOID GSSocketTCP::SetConnected(BOOL bConnected)
{
	InterlockedExchange(reinterpret_cast<volatile LONG*>(&m_bConnected), (LONG)bConnected);
}
BOOL GSSocketTCP::GetConnected(VOID)
{
	return (BOOL)InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(&m_bConnected), 0, 0);
}

BOOL GSSocketTCP::Write(BYTE * Data, DWORD DataLength)
{
	if (!Data || !DataLength)
		return FALSE;

	auto copy = std::make_unique<BYTE[]>(DataLength);
	memcpy(copy.get(), Data, DataLength);
	return WriteOwned(std::move(copy), DataLength);
}

BOOL GSSocketTCP::WriteOwned(std::unique_ptr<BYTE[]> data, DWORD length)
{
	CThreadSync lock(*this);
	if (SubmitWrite(std::move(data), length))
		return TRUE;

	Termination();
	return FALSE;
}

}	}	}
#include "StdAfx.h"
#include "GSClientMgr.h"
#include "GSServer.h"
#include "ConsoleHelper.h"
#include <boost/make_shared.hpp>
#include <climits>
#include "GSAllocator.h"

extern atomic<int>		DebugCount;
extern atomic<int>		ConnectCount;
extern atomic<int>		DisConnectCount;

atomic<int>				NewConnectount = 0;

namespace GSNetwork	{	namespace GSClientMgr	{

GSClientMgr::GSClientMgr(void)
{
}


GSClientMgr::~GSClientMgr(void)
{
}

std::vector<GSCLIENT_PTR> GSClientMgr::SnapshotClients()
{
	std::vector<GSCLIENT_PTR> clients;
	ReadLockGuard lock(m_ClientsLock);
	clients.reserve(m_Clients.size());
	for (const auto& kv : m_Clients)
	{
		if (kv.second != NULL)
			clients.push_back(kv.second);
	}
	return clients;
}

VOID GSClientMgr::AllCloseSocket()
{
	std::vector<GSCLIENT_PTR> clients = SnapshotClients();
	for (const auto& client : clients)
	{
		if (client->GetConnected())
		{
			// [FIX3] 이전: pServer->Close(client->GetTCPSocket()->GetSocket()) -> 락 없이 핸들을 닫음
			client->Close();
		}
	}
}

VOID GSClientMgr::CloseClientsByPair(INT64 pairId)
{
	std::vector<GSCLIENT_PTR> clients = SnapshotClients();
	for (const auto& client : clients)
	{
		if (client->GetClientType() == ClientType::CLIENT &&
			client->GetConnected() &&
			client->GetPair() == pairId)
		{
			client->Close();
		}
	}
}


VOID GSClientMgr::CheckAliveTime()
{
	GSServer::GSServer* pServer = (GSServer::GSServer*)m_GSServer;

	int debug_null_cnt = 0;
	int userTotal = 0;
	int userConnected = 0;
	int serverProxyTotal = 0;
	int serverProxyConnected = 0;
	int registered = 0;
	int acceptWaiting = 0;
	int udpSockets = 0;
	int negativeIoCounters = 0;
	int disconnectedWithoutAccept = 0;
	int missingSockets = 0;
	long long pendingAccepts = 0;
	long long pendingReads = 0;
	long long pendingWrites = 0;

	std::vector<GSCLIENT_PTR> clients = SnapshotClients();
	for (const auto& client : clients)
	{
		if (client == NULL)
		{
			debug_null_cnt++;
			continue;
		}

		++registered;
		const bool isServerClient = (client->GetClientType() == ClientType::SERVER_CLIENT);
		const bool isConnected = (client->GetConnected() != FALSE);
		auto* tcp = client->GetTCPSocket().get();
		auto* udp = client->GetUDPSocket().get();
		auto* socket = tcp ? static_cast<GSNetwork::GSSocket::GSSocket*>(tcp)
			: static_cast<GSNetwork::GSSocket::GSSocket*>(udp);
		if (udp)
		{
			++udpSockets;
			udp->LogReceiveStats();
			udp->TryRestoreIocpRead();
		}
		else if (isServerClient)
		{
			++serverProxyTotal;
			if (isConnected)
				++serverProxyConnected;
		}
		else
		{
			++userTotal;
			if (isConnected)
				++userConnected;
		}
		if (socket)
		{
			const int accepts = socket->m_OLP_REMAIN_COUNT_ACC.load(std::memory_order_relaxed);
			const int reads = socket->m_OLP_REMAIN_COUNT_REC.load(std::memory_order_relaxed);
			const int writes = socket->m_OLP_REMAIN_COUNT_SND.load(std::memory_order_relaxed);

			if (tcp && !isServerClient && accepts > 0 && !isConnected)
				++acceptWaiting;
			if (tcp && !isServerClient && !isConnected && accepts == 0)
				++disconnectedWithoutAccept;
			if (accepts < 0 || reads < 0 || writes < 0)
			{
				if (++negativeIoCounters <= 4)
					SYSLOG().Write("[GSClient/invalid-io-count] ClientId=%lu Accept=%d Read=%d Write=%d\n",
						client->GetId(), accepts, reads, writes);
			}

			pendingAccepts += accepts;
			pendingReads += reads;
			pendingWrites += writes;
		}
		else
		{
			++missingSockets;
		}

		if (client->GetConnected())
		{
			DWORD client_time = client->GetAliveTime();
			DWORD server_check_time = pServer->GetArgument().m_AliveTime;
			DWORD system_tick = GetTickCount();

			if (server_check_time != 0 && client_time != 0 && system_tick - client_time >= server_check_time)
			{
				if (client->GetClientType() != ClientType::SERVER_CLIENT)
				{
					client->m_TryCloseCount++;

					
					if(client->m_TryCloseCount > 1)
					{
						//이 코드는 사실상 들오면 안된다.
						//client->OnDisconnect(client.second, true);
					}
					else if(client->m_TryCloseCount == 1)
					{
						//여기서 서버에서 그냥 close하면 무한 무프 ondisconnect-> close 반복이라 이런식으로 iocp에서 감지하겠끔 해준다.
						// [LOCKFIX] 이전: 지역(스택) 배열 byte data[2]를 비동기 WSASend로 보냄
						//  -> 함수가 끝나면 버퍼가 사라지는데 커널은 아직 그 주소를 읽을 수 있음.
						//  -> 송신 큐에도 넣지 않아서 완료 시 WriteComplete()가 다른 송신 버퍼를 pop해서 해제함.
						// 변경: 힙에 복사하고 송신 큐에 등록하는 WriteRaw() 사용 (동작은 동일하게 1바이트 송신)
						byte data[1] = { 0 };
						client->GetTCPSocket()->WriteRaw(data, 1);
//						pServer->Close(client->GetTCPSocket()->GetSocket());
					}
				}
			}
		}
	}

	for (int i = 0; i < m_Remove_Queue.unsafe_size(); i++)
	{
		GSCLIENT_PTR client;
		if (m_Remove_Queue.try_pop(client) == true)
		{

			DWORD ClientTime = client->m_DeleteTime;
			DWORD SYSTime = GetTickCount();
			int count = client->GetTCPSocket()->m_OLP_REMAIN_COUNT_ACC + client->GetTCPSocket()->m_OLP_REMAIN_COUNT_REC + client->GetTCPSocket()->m_OLP_REMAIN_COUNT_SND;

			int Diff = SYSTime - ClientTime;

			//1분 넘으면 그냥 삭제한다.
			if ((ClientTime < SYSTime && count == 0) || (Diff > (1000 * 60 * 1)))
			{
				if (DelClient(client->GetId()) == FALSE)
				{
					SYSLOG().Write("DelClient is not 0 failed \n");
				}
			}
			else
				m_ReInsert_Queue.push(client);

			if ((ClientTime < SYSTime) && count != 0)
			{
				SYSLOG().Write("count is not 0 %d \n", count);
			}
		}
	}

	//다시 넣는다.  ㅠㅠ
	for (int i = 0; i < m_ReInsert_Queue.unsafe_size(); i++)
	{
		GSCLIENT_PTR client;
		if (m_ReInsert_Queue.try_pop(client) == true)
		{
			m_Remove_Queue.push(client);
		}
	}

	const auto lifetime = GSClient::GetLifetimeStats();
	const int live = DebugCount.load(std::memory_order_relaxed);
	const bool removeQueueEmpty = m_Remove_Queue.empty();
	const auto trackedWrites = pServer->GetPendingWriteCount();
	const int poolInUse = ALLOCATOR.GetOutstandingAllocations<GSClient>();

	char msg[512];
	sprintf_s(msg, sizeof(msg),
		"[Sessions] User(Conn=%d/%d, Wait=%d) | ServerProxy(Conn=%d/%d) | UDP=%d | TotalReg=%d"
		" | Live=%d RemovedLive=%d RemoveQEmpty=%s EmptySlots=%d"
		" | Totals: Accept=%d SlotsReq=%d Disconn=%d\n",
		userConnected, userTotal, acceptWaiting,
		serverProxyConnected, serverProxyTotal,
		udpSockets, registered,
		live, lifetime.RemovedStillLive,
		removeQueueEmpty ? "yes" : "no", debug_null_cnt,
		ConnectCount.load(), NewConnectount.load(), DisConnectCount.load());
	ConsoleHelper::DebugConsoleString(0, msg);
	SYSLOG().Write("%s", msg);

	SYSLOG().Write(
		"[GSClient/lifetime] Created=%llu Destroyed=%llu PeakLive=%d PoolInUse=%d"
		" RemovedFromMap=%llu RemovedStillLive=%d IdsRetiredWithPendingIO=%llu\n",
		lifetime.Created, lifetime.Destroyed, lifetime.PeakLive, poolInUse,
		lifetime.RemovedFromMap, lifetime.RemovedStillLive,
		lifetime.IdsRetiredWithPendingIo);
	SYSLOG().Write(
		"[GSClient/io] RegisteredPending: Accept=%lld Read=%lld Write=%lld"
		" | IOCPTrackedWrites=%zu ClientsWithNegativeCounters=%d\n",
		pendingAccepts, pendingReads, pendingWrites, trackedWrites, negativeIoCounters);
	SYSLOG().Write("[GSClient/registry] DisconnectedWithoutAccept=%d MissingSocket=%d MapSlots=%d\n",
		disconnectedWithoutAccept, missingSockets, registered + debug_null_cnt);
	GSClient::LogDetachedClients();
}

int GSClientMgr::GetActiveSocketCount()
{
	int count = 0;

	std::vector<GSCLIENT_PTR> clients = SnapshotClients();
	for (const auto& client : clients)
	{
		if (client == NULL)
			continue;

		if (client->GetConnected() == FALSE)
			continue;
		
		count++;
	}

	return count;
}

int GSClientMgr::IncClientId()
{
	static std::atomic<int> intAtomic{0};
	int current = intAtomic.load(std::memory_order_relaxed);
	for (;;)
	{
		const int next = (current == INT_MAX) ? 1 : (current + 1);
		if (intAtomic.compare_exchange_weak(current, next, std::memory_order_relaxed))
			return current;
	}
}


GSCLIENT_PTR GSClientMgr::GetClient(int id)
{
	ReadLockGuard lock(m_ClientsLock);
	auto find = m_Clients.find(id);
	if (find == m_Clients.end())
		return NULL;

	return find->second;
}

BOOL GSClientMgr::AddClient(GSCLIENT_PTR newclient)
{
	if (newclient == NULL)
		return FALSE;

	newclient->m_GSServer = this->m_GSServer;	// [LOCKFIX] 다른 스레드에 보이기 전에 먼저 설정

	WriteLockGuard lock(m_ClientsLock);
	auto find = m_Clients.find(newclient->GetId());
	if (find != m_Clients.end() && find->second != NULL)
		printf("alert add client id is exist\n");

	m_Clients[newclient->GetId()] = newclient;
	return TRUE;
}

BOOL GSClientMgr::BookDelClient(int id)
{
	GSCLIENT_PTR client = GetClient(id);	// [LOCKFIX] 임시 객체를 비const 참조로 받던 코드 정리

	if (client == NULL)
		return FALSE;

	//삭제 처리는 5초후에 일괄로처리한다. 
	client->m_DeleteTime = GetTickCount() + 5000;
	m_Remove_Queue.push(client);
	

	return TRUE;
}

BOOL GSClientMgr::DelClient(int id)
{
	GSCLIENT_PTR removed;
	{
		WriteLockGuard lock(m_ClientsLock);
		auto iter = m_Clients.find(id);
		if (iter != m_Clients.end())
		{
			removed = std::move(iter->second);
			m_Clients.erase(iter);
		}
	}
	if (removed)
		removed->MarkRemovedFromMap();

	return TRUE;
}


//모든 문제의 발단
//listen(backlog)수만큼 접속가능하고 거기서 감소 (iocp에서 떨어지는disconnect만큼 acceptex를 해주면딘다.)
//임의로 콜한 disconnect에서 잘못해줬다가는 time_wait close_wait같은 tcp 4hand shake상에서 close_wait이 남게된다.)
//접속 및 종료는 딱딱 맞춰줘야 한다.

void GSClientMgr::StartAccepting()
{
	CThreadSync sync(this);
	m_Accepting.store(true);
}

void GSClientMgr::StopAccepting()
{
	CThreadSync sync(this);
	m_Accepting.store(false);
}

bool GSClientMgr::IsAccepting() const
{
	return m_Accepting.load();
}

void GSClientMgr::CompleteAccept()
{
	std::lock_guard<std::mutex> lock(m_AcceptCompletionLock);
	if (m_PendingAccepts.fetch_sub(1) == 1)
		m_AcceptsDrained.notify_all();
}

void GSClientMgr::WaitForAccepts()
{
	std::unique_lock<std::mutex> lock(m_AcceptCompletionLock);
	m_AcceptsDrained.wait(lock, [this] { return m_PendingAccepts.load() == 0; });
}

BOOL GSClientMgr::NewClient(int count)
{
	auto* server = static_cast<GSServer::GSServer*>(m_GSServer);
	auto listener = server->GetTcpListen();
	return listener && NewClient(listener->GetTCPSocket(), count);
}

BOOL GSClientMgr::NewClient(const boost::shared_ptr<GSPacketTCP>& listener, int count)
{
	auto* server = static_cast<GSServer::GSServer*>(m_GSServer);
	CThreadSync sync(this);
	if (!IsAccepting() || !listener || count <= 0)
		return FALSE;

	const SOCKET listenSocket = listener->GetSocket();
	if (!listenSocket || listenSocket == INVALID_SOCKET)
		return FALSE;

	for (int i = 0; i < count; ++i)
	{
		auto client = ALLOCATOR.Create<GSClient>();
		const int id = IncClientId();
		client->SetId(id);
		client->Create(TCP);
		client->SetAcceptListener(listener);

		auto socket = client->GetTCPSocket();
		socket->m_UseCompress = server->GetArgument().m_UseCompress;
		if (!socket->Initialize() || !AddClient(client))
			return FALSE;

		m_PendingAccepts.fetch_add(1);
		BOOL submitted = FALSE;
		try
		{
			submitted = socket->Accept(listenSocket);
		}
		catch (...)
		{
			CompleteAccept();
			DelClient(id);
			throw;
		}
		if (!submitted)
		{
			CompleteAccept();
			DelClient(id);
			return FALSE;
		}

		NewConnectount.fetch_add(1);
	}
	return TRUE;
}

GSCLIENT_PTR GSClientMgr::NewClient2()
{
	GSServer::GSServer* pServer = (GSServer::GSServer*)m_GSServer;
	CThreadSync Sync(this);
	for (int i = 0; i < 1; i++)
	{
		GSCLIENT_PTR pClient = ALLOCATOR.Create<GSClient>();

		const int newid = IncClientId();

		pClient->SetId(newid);
		pClient->Create(TCP,ClientType::SERVER_CLIENT);
		pClient->m_GSServer = pServer;
		if (pServer != NULL && pClient->GetTCPSocket() != NULL)
		{
			pClient->GetTCPSocket()->m_UseCompress = pServer->GetArgument().m_UseCompress;
		}

		if (AddClient(pClient) == FALSE)
		{
			SYSLOG().Write("NewClient failed...1 \n");
		}

		return pClient;
	}

	return NULL;
}


VOID GSClientMgr::End()
{

}

}	}
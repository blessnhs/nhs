#include "stdafx.h"
#include "ProxyContainer.h"
#include "../server/hubProcess.h"
#include <algorithm>

ProxyHubContainer::ProxyHubContainer(void)
{

}

ProxyHubContainer::~ProxyHubContainer(void)
{
}

bool ProxyHubContainer::Add(GSCLIENT_PTR& pObj)
{
	if (pObj == NULL)
		return false;

	WriteLockGuard lock(m_ProxyLock);
	m_Proxy_Map[pObj->GetId()] = pObj;

	return true;
}

bool ProxyHubContainer::Del(GSCLIENT_PTR& pObj)
{
	if (pObj == NULL)
		return false;

	WriteLockGuard lock(m_ProxyLock);
	auto iter = m_Proxy_Map.find(pObj->GetId());
	if (iter == m_Proxy_Map.end() || iter->second != pObj)
		return false;

	m_Proxy_Map.erase(iter);
	return true;
}

GSCLIENT_PTR ProxyHubContainer::Search(INT64 Id)
{
	ReadLockGuard lock(m_ProxyLock);
	auto iter = m_Proxy_Map.find(static_cast<int>(Id));
	if (iter != m_Proxy_Map.end())
	{
		return iter->second;
	}

	return GSCLIENT_PTR();
}

GSCLIENT_PTR ProxyHubContainer::GetHub(unsigned long id)
{
	std::vector<GSCLIENT_PTR> clients;
	{
		ReadLockGuard lock(m_ProxyLock);
		clients.reserve(m_Proxy_Map.size());
		for (const auto& proxy : m_Proxy_Map)
		{
			if (proxy.second)
				clients.push_back(proxy.second);
		}
	}

	std::vector<GSCLIENT_PTR> connected;
	connected.reserve(clients.size());
	for (const auto& client : clients)
	{
		if (client->GetConnected())
			connected.push_back(client);
	}

	if (!connected.empty())
	{
		std::sort(connected.begin(), connected.end(),
			[](const GSCLIENT_PTR& a, const GSCLIENT_PTR& b) {
				return a->GetId() < b->GetId();
			});
		return connected[id % connected.size()];
	}

	return GSCLIENT_PTR();
}

bool ProxyHubContainer::HasConnectedHub()
{
	std::vector<GSCLIENT_PTR> clients;
	{
		ReadLockGuard lock(m_ProxyLock);
		clients.reserve(m_Proxy_Map.size());
		for (const auto& proxy : m_Proxy_Map)
		{
			if (proxy.second)
				clients.push_back(proxy.second);
		}
	}

	for (const auto& client : clients)
	{
		if (client->GetConnected())
			return true;
	}

	return false;
}


void ProxyHubContainer::Create(INT Count, bool connectNow)
{
	GSServer::GSServer* pServer = (GSServer::GSServer*)&SERVER;

	for (int i = 0; i < Count; i++)
	{
		auto pClient = pServer->GetClientMgr().NewClient2();
		if (pClient == NULL)
		{
			SYSLOG().Write(" ProxyHubContainer::Initialize failed...1 \n");
			break;
		}


		pClient->SetHandler<HubProcess>();
		Add(pClient);
	}

	if (connectNow)
		TryConnect();

}


void ProxyHubContainer::TryConnect()
{
	std::unique_lock<CGSLock> connectLock(m_ConnectLock, std::try_to_lock);
	if (!connectLock.owns_lock())
		return;

	std::vector<GSCLIENT_PTR> clients;
	{
		ReadLockGuard lock(m_ProxyLock);
		clients.reserve(m_Proxy_Map.size());
		for (const auto& proxy : m_Proxy_Map)
		{
			if (proxy.second)
				clients.push_back(proxy.second);
		}
	}

	for (const auto& client : clients)
	{
		if (client->GetConnected() || Search(client->GetId()) != client)
			continue;

		auto socket = client->GetTCPSocket();
		if (socket == NULL)
			continue;

		const SOCKET handle = socket->Connect2(INI.HubIp, INI.HubPort);
		if (!handle)
		{
			const int error = WSAGetLastError();
			socket->Termination();
			SYSLOG().Write("[Front/HUB link] TCP connect failed client=%lu port=%u wsa=%d\n",
				client->GetId(), static_cast<unsigned>(INI.HubPort), error);
			break;
		}

		if (!socket->RegisterIocp(SERVER, static_cast<ULONG_PTR>(client->GetId()) + 1) ||
			!socket->Initialize())
		{
			socket->Termination();
			SYSLOG().Write("[Front/HUB link] IOCP registration or socket setup failed client=%lu\n", client->GetId());
			continue;
		}

		// A first completion can arrive as soon as the read is submitted.
		// Publish readiness before an IOCP disconnect handler can inspect it.
		bool readStarted = false;
		{
			GSCLIENT::CThreadSync clientLock(client.get());
			if (Search(client->GetId()) == client && client->InitializeReadForIocp())
			{
				client->SetConnected(true);
				readStarted = true;
			}
		}
		if (!readStarted)
		{
			socket->Termination();
			SYSLOG().Write("[Front/HUB link] First read was not registered client=%lu\n", client->GetId());
		}
	}
}

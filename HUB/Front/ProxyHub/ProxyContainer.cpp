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
	m_Probes[pObj->GetId()] = {};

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

	m_Probes.erase(iter->first);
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
	std::vector<GSCLIENT_PTR> connected;
	{
		ReadLockGuard lock(m_ProxyLock);
		for (const auto& proxy : m_Proxy_Map)
		{
			const auto probe = m_Probes.find(proxy.first);
			if (proxy.second && proxy.second->GetConnected() &&
				probe != m_Probes.end() && probe->second.ready)
				connected.push_back(proxy.second);
		}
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
		if (Search(client->GetId()) != client)
			continue;
		if (client->GetConnected())
		{
			CheckVersionProbe(client);
			continue;
		}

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

void ProxyHubContainer::ConfirmVersionProbe(const GSCLIENT_PTR& client)
{
	bool becameReady = false;
	{
		WriteLockGuard lock(m_ProxyLock);
		const auto link = m_Proxy_Map.find(client->GetId());
		const auto probe = m_Probes.find(client->GetId());
		if (link == m_Proxy_Map.end() || link->second != client ||
			probe == m_Probes.end() || !probe->second.deadline)
			return;

		auto& health = probe->second;
		becameReady = !health.ready;
		health.ready = true;
		health.deadline = 0;
		health.next = GetTickCount64() + 30000;
	}
	if (becameReady)
		SYSLOG().Write("[Front/HUB link] version probe ready proxy=%lu\n", client->GetId());
}

void ProxyHubContainer::CheckVersionProbe(const GSCLIENT_PTR& client)
{
	bool timedOut = false;
	{
		WriteLockGuard lock(m_ProxyLock);
		const auto link = m_Proxy_Map.find(client->GetId());
		const auto probe = m_Probes.find(client->GetId());
		if (link == m_Proxy_Map.end() || link->second != client || probe == m_Probes.end())
			return;

		const auto now = GetTickCount64();
		auto& health = probe->second;
		if (health.deadline)
		{
			if (now < health.deadline)
				return;
			health.ready = false;
			health.deadline = 0;
			health.next = now + 8000;
			timedOut = true;
		}
		else
		{
			if (now < health.next)
				return;
			health.deadline = now + 8000;
		}
	}
	if (timedOut)
	{
		SYSLOG().Write("[Front/HUB link] version probe timed out proxy=%lu\n", client->GetId());
		client->Close();
		return;
	}

	VERSION_REQ request;
	std::string payload;
	if (!request.SerializeToString(&payload) ||
		!client->GetTCPSocket()->WritePacket(request.id(), 0,
			reinterpret_cast<const BYTE*>(payload.c_str()), static_cast<DWORD>(payload.size()), VersionProbeSid))
	{
		SYSLOG().Write("[Front/HUB link] version probe submission failed proxy=%lu\n", client->GetId());
		client->Close();
	}
}

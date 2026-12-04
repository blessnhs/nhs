#include "stdafx.h"

#include "GSFront.h"
#include "FrontProcess.h"
#include "IUdpProcess.h"

GSFront::GSFront(void)
{
}


GSFront::~GSFront(void)
{
}

BOOL GSFront::Disconnect(GSCLIENT_PTR pSession)
{
	if (!pSession)
		return FALSE;

	const auto type = pSession->GetClientType();
	const char* typeName = type == CLIENT ? "CLIENT" : type == SERVER_CLIENT ? "SERVER_CLIENT" : "UNKNOWN";
	const auto sid = static_cast<unsigned long>(pSession->GetId());
	const auto proxyId = static_cast<long long>(type == SERVER_CLIENT ? pSession->GetId() : pSession->GetPair());
	const int handlerAssigned = pSession->GetProcess() != NULL ? 1 : 0;
	const char* format = "[Front/disconnect] type=%s sid=%lu proxy=%lld handlerAssigned=%d\n";
	printf(format, typeName, sid, proxyId, handlerAssigned);
	SYSLOG().Write(format, typeName, sid, proxyId, handlerAssigned);

	if (type == SERVER_CLIENT)
	{
		const INT64 deadProxyId = static_cast<INT64>(pSession->GetId());
		PROXYHUB.Del(pSession);
		PROXYHUB.Create(1, false);

		if (!PROXYHUB.HasConnectedHub())
		{
			AllClose();
		}
		else
		{
			GetClientMgr().CloseClientsByPair(deadProxyId);
		}
	}
	else if (type == CLIENT)
	{
		// AcceptEx 대기 상태에서 바로 끊긴 미접속 슬롯은 HUB로 로그아웃을 보내지 않는다.
		if (pSession->GetProcess() == NULL)
			return TRUE;

		GSCLIENT_PTR hub;
		const INT64 pinnedProxyId = pSession->GetPair();
		if (pinnedProxyId >= 0)
		{
			hub = PROXYHUB.Search(pinnedProxyId);
			if (hub != NULL && hub->GetConnected() == FALSE)
				hub.reset();
		}
		if (hub == NULL)
		{
			hub = PROXYHUB.GetHub(pSession->GetId());
		}
		if (hub != NULL && hub->GetConnected() != FALSE)
		{
			CLIENT_LOGOUT_REQ res;
			SEND_PROTO_BUFFER(res, hub, pSession->GetId())
		}
	}

	return TRUE;
}

VOID GSFront::Accept(GSCLIENT_PTR object)
{
	object->SetHandler<FrontProcess>();
	auto hub = PROXYHUB.GetHub(object->GetId());
	object->SetPair(hub != NULL ? static_cast<INT64>(hub->GetId()) : -1);
}


BOOL GSFront::Initialize()
{
	INI.Load();

	SYSTEM_INFO SystemInfo; 
	GetSystemInfo(&SystemInfo);
	WORD dwThreadNum = static_cast<WORD>(2 * SystemInfo.dwNumberOfProcessors);

	GSArgument _arg;

	_arg.m_BindPort  = static_cast<WORD>(m_Ini.Port);
	_arg.m_DBThreadCnt = dwThreadNum;
	_arg.m_LogicThreadCnt = dwThreadNum;
	_arg.m_MaxClient = static_cast<WORD>(m_Ini.MaxUser);
	if (!_arg.LoadTcpBindEndpoints("./Front.ini"))
	{
		SYSLOG().Write("[TCP/startup] Invalid TCP_BIND configuration in Front.ini\n");
		return FALSE;
	}
	_arg.m_Naggle = false;
	if (INI.AliveSeconds != -1)
		_arg.m_AliveTime = INI.AliveSeconds * 1000;
	else
		_arg.m_AliveTime = 0;

	_arg.m_UseCompress = false; //릴레이서버 그냥 릴레이만 한다.

	const WORD primaryPort = _arg.m_TcpBindEndpoints.empty()
		? _arg.m_BindPort : _arg.m_TcpBindEndpoints.front().Port;
	if (!Create(_arg))
	{
		SYSLOG().Write("[Front/startup] Network startup failed port=%u\n", static_cast<unsigned>(primaryPort));
		return FALSE;
	}
	SYSLOG().Write("[Front/startup] Network listening primaryTcpPort=%u maxClients=%u\n",
		static_cast<unsigned>(primaryPort), static_cast<unsigned>(_arg.m_MaxClient));

	//default
	//
	SetHandler<IUdpProcess>();
	
	return TRUE;
}

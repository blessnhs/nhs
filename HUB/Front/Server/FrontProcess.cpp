#include "StdAfx.h"

#include "FrontProcess.h"
#include "Base64.h"

using namespace google;

FrontProcess::FrontProcess(void)
{
}


FrontProcess::~FrontProcess(void)
{
}

VOID FrontProcess::Process(boost::shared_ptr<XDATA> pBuffer,boost::shared_ptr<GSClient> Client)
{
	try
	{	//로그인 하지 않은 유저가 패킷을 요청 했을때
		// 버전이나 로그인 패킷이 아닌 경우 처리하지 않는다.
		if (pBuffer->MainId != ID_PKT_VERSION_REQ && pBuffer->MainId != ID_PKT_LOGIN_REQ)
		{
		}
		// 내부 서버간 프로토콜은 외부 클라이언트에서 직접 전달하지 못하도록 차단한다.
		if (pBuffer->MainId == ID_PKT_CLIENT_LOGOUT_REQ || pBuffer->MainId == ID_PKT_CLIENT_KICK)
		{
			return;
		}
#ifdef  _DEBUG
		const google::protobuf::EnumDescriptor* descriptor = PROTOCOL_descriptor();

		std::string name;
		if (descriptor->FindValueByNumber(pBuffer->MainId) != NULL)
			name = descriptor->FindValueByNumber(pBuffer->MainId)->name();

	//	if (pBuffer->MainId != ID_PKT_ROOM_LIST_REQ && pBuffer->MainId != ID_PKT_PRAY_MESSAGE_REQ)
	//		BLOG("%s MainProtocol %s Length %d\n", __FUNCTION__, name.c_str(), pBuffer->Length);
#endif //  _DEBUG
		
		//hub로 전송 (접속 시 고정된 프록시 링크를 유지하여 패킷 순서 및 종료 동기화를 보장)
		GSCLIENT_PTR hub;
		const INT64 pinnedProxyId = Client->GetPair();
		if (pinnedProxyId < 0)
		{
			hub = PROXYHUB.GetHub(Client->GetId());
			if (hub != NULL)
			{
				Client->SetPair(static_cast<INT64>(hub->GetId()));
			}
		}
		else
		{
			hub = PROXYHUB.Search(pinnedProxyId);
		}

		const bool versionRequest = pBuffer->MainId == ID_PKT_VERSION_REQ;
		if (hub == NULL || !hub->GetConnected())
		{
			if (versionRequest)
				SYSLOG().Write("[VERSION/Front] request dropped sid=%lu proxy=%lld reason=hub-unavailable\n",
					Client->GetId(), pinnedProxyId);
			return;

		}
		const BOOL submitted = hub->GetTCPSocket()->RelayPacket(pBuffer->MainId, pBuffer->SubId,
			pBuffer->IsCompress, pBuffer->m_Buffer.GetBuffer(), pBuffer->m_Buffer.GetLength(), Client->GetId());
		if (versionRequest)
			SYSLOG().Write("[VERSION/Front] request sid=%lu proxy=%lu submitted=%d\n",
				Client->GetId(), hub->GetId(), submitted);


	}
	catch (int error)
	{
		SYSLOG().Write("[Front/client packet] %s: integer exception=%d client=%lu protocol=%u\n",
			__FUNCTION__, error, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
	}
	catch (const std::exception&)
	{
		SYSLOG().Write("[Front/client packet] %s: standard exception client=%lu protocol=%u\n",
			__FUNCTION__, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
		throw;
	}
	catch (...)
	{
		SYSLOG().Write("[Front/client packet] %s: unknown exception client=%lu protocol=%u\n",
			__FUNCTION__, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
		throw;
	}
}


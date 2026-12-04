#include "StdAfx.h"

#include "HubProcess.h"
#include "IUdpProcess.h"
#include "Base64.h"

using namespace google;

HubProcess::HubProcess(void)
{
}


HubProcess::~HubProcess(void)
{
}

VOID HubProcess::Process(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> Client)
{
	try
	{	//로그인 하지 않은 유저가 패킷을 요청 했을때
		// 버전이나 로그인 패킷이 아닌 경우 처리하지 않는다.
		if (pBuffer->MainId != ID_PKT_VERSION_REQ && pBuffer->MainId != ID_PKT_LOGIN_REQ)
		{
		}
#ifdef  _DEBUG
		const google::protobuf::EnumDescriptor* descriptor = PROTOCOL_descriptor();
		//std::string name = descriptor->FindValueByNumber(pBuffer->MainId)->name();

	//	if(MainProtocol != ID_PKT_ROOM_LIST_REQ && MainProtocol != ID_PKT_PRAY_MESSAGE_REQ)
	//		BLOG("%s MainProtocol %s Length %d\n", __FUNCTION__, name.c_str(), Length);

#endif

		// HUB → Front 내부 전용: UDP 중계 허용 토큰. 클라이언트로 보내지 않고 여기서 처리
		if (pBuffer->MainId == ID_PKT_UDP_RELAY_ALLOW)
		{
			UDP_RELAY_ALLOW allow;
			if (!pBuffer->IsCompress && allow.ParseFromArray(pBuffer->m_Buffer.GetBuffer(), static_cast<int>(pBuffer->m_Buffer.GetLength())))
				FrontUdpRelay::Allow(allow.var_token());
			return;
		}

		const bool versionReply = pBuffer->MainId == ID_PKT_VERSION_RES;
		const DWORD sid = static_cast<DWORD>(pBuffer->Reserve2);
		if (versionReply && sid == ProxyHubContainer::VersionProbeSid)
		{
			VERSION_RES response;
			if (response.ParseFromArray(pBuffer->m_Buffer.GetBuffer(), pBuffer->Length) &&
				response.var_code() == Success)
				PROXYHUB.ConfirmVersionProbe(Client);
			return;
		}
		if (versionReply)
		{
			const char* format = "[VERSION/Front] received from HUB sid=%lu proxy=%lu bytes=%lu\n";
			const auto proxy = static_cast<unsigned long>(Client->GetId());
			const auto bytes = static_cast<unsigned long>(pBuffer->Length);
			printf(format, sid, proxy, bytes);
			SYSLOG().Write(format, sid, proxy, bytes);
		}

		GSCLIENT_PTR pPair = SERVER.GetClient(sid);
		if (versionReply && (!pPair || !pPair->GetConnected()))
			SYSLOG().Write("[VERSION/Front] reply dropped sid=%lu proxy=%lu reason=%s\n",
				sid, Client->GetId(), pPair ? "client-disconnected" : "client-not-found");
		if (pPair != NULL)
		{
			if (pPair->GetConnected() == FALSE)
				return;
			const auto pinned = pPair->GetPair();
			if (pinned != static_cast<INT64>(Client->GetId()))
			{
				if (versionReply)
					SYSLOG().Write("[VERSION/Front] proxy mismatch sid=%lu proxy=%lu pinned=%lld\n",
						sid, Client->GetId(), pinned);
				return;
			}

			if (pBuffer->MainId == ID_PKT_CLIENT_KICK)
			{
			//	CLIENT_KICK kick;
			//	SEND_PROTO_BUFFER(kick, pPair,0)

				pPair->Close();	// [FIX3] 소켓 락 아래에서 닫기 (이전: SERVER.Close(GetSocket()) -> 핸들 재사용 위험)
			}
			else { //그냥 전달만 한다.
				const BOOL submitted = pPair->GetTCPSocket()->RelayPacket(pBuffer->MainId, pBuffer->SubId,
					pBuffer->IsCompress, pBuffer->m_Buffer.GetBuffer(), pBuffer->m_Buffer.GetLength(), pBuffer->Reserve2);
				if (versionReply)
					SYSLOG().Write("[VERSION/Front] reply sid=%lu proxy=%lu submitted=%d\n",
						sid, Client->GetId(), submitted);
			}
		}
	
	}
	catch (int error)
	{
		SYSLOG().Write("[Front/HUB reply] %s: integer exception=%d client=%lu protocol=%u\n",
			__FUNCTION__, error, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
	}
	catch (const std::exception&)
	{
		SYSLOG().Write("[Front/HUB reply] %s: standard exception client=%lu protocol=%u\n",
			__FUNCTION__, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
		throw;
	}
	catch (...)
	{
		SYSLOG().Write("[Front/HUB reply] %s: unknown exception client=%lu protocol=%u\n",
			__FUNCTION__, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
		throw;
	}
}


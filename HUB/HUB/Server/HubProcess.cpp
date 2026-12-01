#include "StdAfx.h"

#include "HubProcess.h"
#include "PacketRegistry.h"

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
	{
		PlayerPtr pPlayer = PLAYERMGR.SearchByFrontSid(static_cast<DWORD>(pBuffer->Reserve2));
		if (pPlayer != NULL)
		{
			pPlayer->m_AliveTime.store(GetTickCount(), std::memory_order_relaxed);
		}

		// HUB_PACKET(...) 으로 등록된 핸들러 (HubPackets_*.cpp)
		if (HubPacket::Dispatch(pBuffer, Client))
			return;

		static std::atomic<unsigned long> s_unknown{0};
		HubPacket::LogLimited(s_unknown, "[HubPacket] %sunregistered id=%u frontSid=%lu (count=%lu)\n", "",
			pBuffer->MainId, static_cast<DWORD>(pBuffer->Reserve2));
	}
	catch (int error)
	{
		SYSLOG().Write("[HUB/Front packet] %s: integer exception=%d client=%lu protocol=%u\n",
			__FUNCTION__, error, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
	}
	catch (const std::exception&)
	{
		SYSLOG().Write("[HUB/Front packet] %s: standard exception client=%lu protocol=%u\n",
			__FUNCTION__, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
		throw;
	}
	catch (...)
	{
		SYSLOG().Write("[HUB/Front packet] %s: unknown exception client=%lu protocol=%u\n",
			__FUNCTION__, Client ? Client->GetId() : 0UL,
			pBuffer ? static_cast<unsigned>(pBuffer->MainId) : 0u);
		throw;
	}
}

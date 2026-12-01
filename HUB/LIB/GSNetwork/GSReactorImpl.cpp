#include "StdAfx.h"
#include "GSReactorImpl.h"
#include "GSExecuteArgument.h"
#include <process.h>

namespace GSFrames	{	namespace GSReactorImpl	{

unsigned int __stdcall HandleEvent(LPVOID parameter)
{
	GSReactorImpl *Owner = (GSReactorImpl*) parameter;

	Owner->_HandleEvent();

	return 0;
}

void GSReactorImpl::_HandleEvent()
{
	while (TRUE)
	{
		IMessagePtr pJob;
		{
			std::unique_lock<std::mutex> lock(m_QueueMutex);
			m_QueueCv.wait(lock, [this] { return m_Stopped || !m_JobList.empty(); });

			if (m_Stopped && m_JobList.empty())
				break;

			pJob = std::move(m_JobList.front());
			m_JobList.pop_front();
		}

		if (pJob == NULL)
			continue;

		if (pJob->pHandler != NULL)
			pJob->pHandler->OnEvt(pJob);
	}
}

GSReactorImpl::GSReactorImpl()
	: m_Stopped(false)
	, m_hThread(NULL)
{
}


GSReactorImpl::~GSReactorImpl(void)
{
	Terminate();
}

int GSReactorImpl::Initialize()
{
	{
		std::lock_guard<std::mutex> lock(m_QueueMutex);
		m_Stopped = false;
	}

	unsigned int WorkerId = 0;
	m_hThread = reinterpret_cast<HANDLE>(_beginthreadex(NULL, 0, HandleEvent, (LPVOID)this, 0, &WorkerId));
	if (m_hThread == NULL)
	{
		SYSLOG().Write("GSReactorImpl _beginthreadex failed\n");
		return 1;
	}

	return 0;
}

void GSReactorImpl::Terminate()
{
	{
		std::lock_guard<std::mutex> lock(m_QueueMutex);
		m_Stopped = true;
	}
	m_QueueCv.notify_all();

	if (m_hThread != NULL)
	{
		if (GetThreadId(m_hThread) != GetCurrentThreadId())
			WaitForSingleObject(m_hThread, INFINITE);
		CloseHandle(m_hThread);
		m_hThread = NULL;
	}
}


bool GSReactorImpl::Register(IMessagePtr Msg)
{
	{
		std::lock_guard<std::mutex> lock(m_QueueMutex);
		if (m_Stopped)
			return FALSE;
		m_JobList.push_back(std::move(Msg));
	}
	m_QueueCv.notify_one();

	return TRUE;
}

bool GSReactorImpl::Remove(IMessagePtr Msg)
{
	return TRUE;
}

IMessagePtr GSReactorImpl::GetMsg()
{
	std::lock_guard<std::mutex> lock(m_QueueMutex);
	if (m_JobList.empty())
		return IMessagePtr();

	IMessagePtr pHandler = std::move(m_JobList.front());
	m_JobList.pop_front();
	return pHandler;
}

}	}

#include "StdAfx.h"
#include "GSProactorImpl.h"
#include "GSExecuteArgument.h"
#include <process.h>

namespace GSFrames	{	namespace GSProactorImpl	{

GSProactorImpl::GSProactorImpl(void)
	: m_InputThreadCnt(0)
{
}


GSProactorImpl::~GSProactorImpl(void)
{
	Remove();

	WriteLockGuard lock(m_MapLock);
	m_JobMap.clear();
}

std::shared_ptr<GSProactorImpl::JobQueue> GSProactorImpl::GetJobQueue(int Type)
{
	// 빠른 경로: 이미 있으면 공유 락으로 조회
	{
		ReadLockGuard lock(m_MapLock);
		auto it = m_JobMap.find(Type);
		if (it != m_JobMap.end() && it->second != nullptr)
			return it->second;
	}

	// 느린 경로: 배타 락 안에서 다시 확인 후 생성
	WriteLockGuard lock(m_MapLock);
	auto& entry = m_JobMap[Type];
	if (entry == nullptr)
	{
		entry = std::make_shared<JobQueue>();
		if (m_Stopping.load(std::memory_order_acquire))
			entry->Stopped = true;
	}
	return entry;
}

bool GSProactorImpl::Create(int InputTheadCnt)
{
	m_InputThreadCnt = InputTheadCnt;
	m_Stopping.store(false, std::memory_order_release);
	return TRUE;
}

bool GSProactorImpl::Activate(int Type,int TCnt)
{
	// 실행 스레드가 돌기 전에 큐를 만들어 둔다
	GetJobQueue(Type);

	unsigned int WorkerId = 0;
	for (int i = 0; i < TCnt; i++)
	{
		GSExecuteArgument *argument = new GSExecuteArgument();
		argument->m_ExecuteType		= Type;
		argument->m_ProcactorImpl   = this;
		argument->m_Id = WorkerId = i;

		HANDLE hThread = reinterpret_cast<HANDLE>(_beginthreadex(NULL, 0, ExecuteThread, (LPVOID)argument, 0, &WorkerId));
		if (hThread == NULL)
		{
			delete argument;
			SYSLOG().Write("[Job worker] _beginthreadex failed queue=%d worker=%d\n", Type, i);
			return FALSE;
		}

		std::lock_guard<std::mutex> lock(m_ThreadLock);
		m_WorkerThreads.push_back(hThread);
	}

	return TRUE;
}

bool GSProactorImpl::RegisterCommand(IMessagePtr msg)
{
	if (msg == NULL)
	{
		SYSLOG().Write("pJob is null");
		return FALSE;
	}

	return Register(msg->Type, msg);
}

bool GSProactorImpl::Remove()
{
	m_Stopping.store(true, std::memory_order_release);

	std::vector<std::shared_ptr<JobQueue>> queues;
	{
		ReadLockGuard lock(m_MapLock);
		queues.reserve(m_JobMap.size());
		for (const auto& kv : m_JobMap)
		{
			if (kv.second != nullptr)
				queues.push_back(kv.second);
		}
	}

	for (const auto& q : queues)
	{
		{
			std::lock_guard<std::mutex> lock(q->Mutex);
			q->Stopped = true;
		}
		q->Cv.notify_all();
	}

	std::vector<HANDLE> threads;
	{
		std::lock_guard<std::mutex> lock(m_ThreadLock);
		threads.swap(m_WorkerThreads);
	}

	const DWORD currentTid = GetCurrentThreadId();
	for (HANDLE hThread : threads)
	{
		if (hThread != NULL)
		{
			if (GetThreadId(hThread) != currentTid)
				WaitForSingleObject(hThread, INFINITE);
			CloseHandle(hThread);
		}
	}

	return true;
}

bool GSProactorImpl::Register(int Type,IMessagePtr Msg)
{
	if (m_Stopping.load(std::memory_order_acquire))
		return FALSE;

	std::shared_ptr<JobQueue> q = GetJobQueue(Type);
	{
		std::lock_guard<std::mutex> lock(q->Mutex);
		if (q->Stopped)
			return FALSE;
		q->Queue.push_back(std::move(Msg));
	}
	q->Cv.notify_one();

	return TRUE;
}

unsigned int __stdcall ExecuteThread(LPVOID parameter)
{
	std::unique_ptr<GSExecuteArgument> Owner(static_cast<GSExecuteArgument*>(parameter));

	int ProcId = Owner->m_ExecuteType;

	while (Owner->m_ProcactorImpl->Handle_Event(ProcId))
	{
	}

	return 0;
}

bool GSProactorImpl::Handle_Event(int ProcId)
{
	std::shared_ptr<JobQueue> q = GetJobQueue(ProcId);

	IMessagePtr pJob;
	{
		std::unique_lock<std::mutex> lock(q->Mutex);
		q->Cv.wait(lock, [&q] { return q->Stopped || !q->Queue.empty(); });

		if (q->Queue.empty())
			return false;

		pJob = std::move(q->Queue.front());
		q->Queue.pop_front();
	}

	if (pJob != NULL)
	{
		try
		{
			pJob->Execute(pJob->Message);
		}
		catch (const std::exception& error)
		{
			SYSLOG().Write("[Job worker] Exception queue=%d type=%d subtype=%d detail=%.512s\n",
				ProcId, pJob->Type, pJob->SubType, error.what());
		}
		catch (...)
		{
			SYSLOG().Write("[Job worker] Unknown exception queue=%d type=%d subtype=%d\n",
				ProcId, pJob->Type, pJob->SubType);
		}
	}
	else
		SYSLOG().Write("execute pjob is null");

	return true;
}

}	}

#pragma once

#ifndef _WINDOWS_
#include <windows.h>
#endif

/**
 * @brief Windows Slim Reader/Writer Lock(`SRWLOCK`)을 감싸 공유(읽기) 및 배타(쓰기) 잠금을 제공하는 래퍼 클래스입니다.
 *
 * @note `SRWLOCK`은 재귀적 잠금을 지원하지 않으므로 동일 스레드에서 중복 획득하거나 읽기 락을 쓰기 락으로 업그레이드하면 교착 상태가 발생합니다.
 */
class SRWLock
{
public:
	/**
	 * @brief 내부 `SRWLOCK` 구조체를 `InitializeSRWLock`으로 초기화합니다.
	 */
	SRWLock()
	{
		InitializeSRWLock(&m_Lock);
	}

	/**
	 * @brief 복사 생성은 금지되어 있습니다.
	 */
	SRWLock(const SRWLock&) = delete;
	/**
	 * @brief 복사 대입은 금지되어 있습니다.
	 *
	 * @return 삭제된 연산자이므로 사용되지 않습니다.
	 */
	SRWLock& operator=(const SRWLock&) = delete;

	/**
	 * @brief 공유(읽기) 모드로 잠금을 획득합니다.
	 */
	void LockShared()
	{
		AcquireSRWLockShared(&m_Lock);
	}

	/**
	 * @brief 공유(읽기) 모드로 획득한 잠금을 해제합니다.
	 */
	void UnlockShared()
	{
		ReleaseSRWLockShared(&m_Lock);
	}

	/**
	 * @brief 배타(쓰기) 모드로 잠금을 획득합니다.
	 */
	void LockExclusive()
	{
		AcquireSRWLockExclusive(&m_Lock);
	}

	/**
	 * @brief 배타(쓰기) 모드로 획득한 잠금을 해제합니다.
	 */
	void UnlockExclusive()
	{
		ReleaseSRWLockExclusive(&m_Lock);
	}

	/**
	 * @brief 내부 Windows `SRWLOCK` 객체의 원시 포인터를 반환합니다.
	 *
	 * @return 내부 `SRWLOCK` 구조체 포인터.
	 */
	SRWLOCK* NativeHandle()
	{
		return &m_Lock;
	}

private:
	SRWLOCK m_Lock;
};

/**
 * @brief `SRWLock`의 공유(읽기) 잠금을 생성 시 획득하고 스코프 종료 시 자동 해제하는 RAII 가드입니다.
 */
class ReadLockGuard
{
public:
	/**
	 * @brief 지정한 `SRWLock`의 공유(읽기) 잠금을 획득합니다.
	 *
	 * @param lock 공유 모드로 잠글 `SRWLock` 인스턴스 참조.
	 */
	explicit ReadLockGuard(SRWLock& lock) : m_Lock(lock)
	{
		m_Lock.LockShared();
	}

	/**
	 * @brief 획득했던 공유(읽기) 잠금을 해제합니다.
	 */
	~ReadLockGuard()
	{
		m_Lock.UnlockShared();
	}

	/**
	 * @brief 복사 생성은 금지되어 있습니다.
	 */
	ReadLockGuard(const ReadLockGuard&) = delete;
	/**
	 * @brief 복사 대입은 금지되어 있습니다.
	 *
	 * @return 삭제된 연산자이므로 사용되지 않습니다.
	 */
	ReadLockGuard& operator=(const ReadLockGuard&) = delete;

private:
	SRWLock& m_Lock;
};

/**
 * @brief `SRWLock`의 배타(쓰기) 잠금을 생성 시 획득하고 스코프 종료 시 자동 해제하는 RAII 가드입니다.
 */
class WriteLockGuard
{
public:
	/**
	 * @brief 지정한 `SRWLock`의 배타(쓰기) 잠금을 획득합니다.
	 *
	 * @param lock 배타 모드로 잠글 `SRWLock` 인스턴스 참조.
	 */
	explicit WriteLockGuard(SRWLock& lock) : m_Lock(lock)
	{
		m_Lock.LockExclusive();
	}

	/**
	 * @brief 획득했던 배타(쓰기) 잠금을 해제합니다.
	 */
	~WriteLockGuard()
	{
		m_Lock.UnlockExclusive();
	}

	/**
	 * @brief 복사 생성은 금지되어 있습니다.
	 */
	WriteLockGuard(const WriteLockGuard&) = delete;
	/**
	 * @brief 복사 대입은 금지되어 있습니다.
	 *
	 * @return 삭제된 연산자이므로 사용되지 않습니다.
	 */
	WriteLockGuard& operator=(const WriteLockGuard&) = delete;

private:
	SRWLock& m_Lock;
};

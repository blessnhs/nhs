#pragma once

/**
 * @brief Windows `CRITICAL_SECTION`의 수명 주기를 RAII로 관리하고 C++ 표준 Lockable 인터페이스를 제공하는 래퍼 클래스입니다.
 *
 * @note `CRITICAL_SECTION` 기반이므로 동일 스레드의 재귀적(중첩) 잠금 획득을 허용하며, 복사는 금지됩니다.
 */
class CGSLock
{

public:
	/**
	 * @brief 내부 `CRITICAL_SECTION` 객체를 초기화합니다.
	 */
	CGSLock()
	{
		InitializeCriticalSection(&mSync);
	}

	/**
	 * @brief 내부 `CRITICAL_SECTION` 리소스를 해제합니다.
	 */
	~CGSLock()
	{
		DeleteCriticalSection(&mSync);
	}

	/**
	 * @brief `CRITICAL_SECTION` 소유권을 획득할 때까지 대기합니다.
	 */
	inline void Enter()
	{
		EnterCriticalSection(&mSync);
	}

	/**
	 * @brief 현재 스레드가 획득한 `CRITICAL_SECTION` 소유권을 한 단계 해제합니다.
	 */
	inline void Leave()
	{
		LeaveCriticalSection(&mSync);
	}

	/**
	 * @brief `std::lock_guard` 등 표준 잠금 가드 호환을 위해 `Enter()`를 호출하여 잠금을 획득합니다.
	 */
	void lock() { Enter(); }
	/**
	 * @brief `std::lock_guard` 등 표준 잠금 가드 호환을 위해 `Leave()`를 호출하여 잠금을 해제합니다.
	 */
	void unlock() { Leave(); }
	/**
	 * @brief 차단 대기 없이 `CRITICAL_SECTION` 소유권 획득을 시도합니다.
	 *
	 * @return 잠금 획득에 성공하면 `true`, 다른 스레드가 이미 소유 중이면 `false`.
	 */
	bool try_lock() { return TryEnterCriticalSection(&mSync) != FALSE; }

	/**
	 * @brief 복사 생성은 금지되어 있습니다.
	 */
	CGSLock(const CGSLock&) = delete;
	/**
	 * @brief 복사 대입은 금지되어 있습니다.
	 *
	 * @return 삭제된 연산자이므로 사용되지 않습니다.
	 */
	CGSLock& operator=(const CGSLock&) = delete;

private:
	CRITICAL_SECTION	mSync;
};


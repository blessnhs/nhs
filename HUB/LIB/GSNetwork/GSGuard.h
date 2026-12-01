#pragma once

#include "Lock.h"

// [LOCKFIX] 2026-11-26
// 이전: static CGSLock mSync  -> 같은 클래스(T)의 모든 객체가 락 하나를 공유(서버 전역 직렬화)
// 변경: 객체(인스턴스)마다 락 하나. 사용법: CThreadSync Sync(this);
// CRITICAL_SECTION 기반이라 같은 스레드의 재진입(중첩 잠금)은 계속 허용된다.
/**
 * @brief CRTP 파생 클래스의 각 인스턴스에 독립된 `CGSLock`(`CRITICAL_SECTION`)과 RAII 잠금 가드를 제공합니다.
 *
 * @note 인스턴스별로 별도 락을 보유하며, `CRITICAL_SECTION` 기반이므로 동일 스레드의 재진입(중첩 잠금)이 허용됩니다.
 */
template <class T>
class GSGuard
{
public:
	/**
	 * @brief 소유 객체의 `CGSLock`을 생성 시 획득하고 스코프 종료 시 자동 해제하는 RAII 잠금 가드입니다.
	 */
	class CThreadSync
	{
	public:
		/**
		 * @brief 지정한 소유 객체의 `CRITICAL_SECTION` 잠금을 획득합니다.
		 *
		 * @param Owner 잠금을 획득할 대상 `GSGuard<T>` 인스턴스 포인터. `nullptr`이 아니어야 합니다.
		 */
		explicit CThreadSync(GSGuard<T>* Owner)
			: m_Owner(Owner)
		{
			m_Owner->mSync.Enter();
		}

		/**
		 * @brief 소유 객체의 `CRITICAL_SECTION` 잠금을 해제합니다.
		 */
		~CThreadSync(VOID)
		{
			m_Owner->mSync.Leave();
		}

	private:
		/**
		 * @brief 복사 생성을 금지하기 위한 비공개 선언입니다.
		 */
		CThreadSync(const CThreadSync&);
		/**
		 * @brief 복사 대입을 금지하기 위한 비공개 선언입니다.
		 *
		 * @return 구현되지 않은 비공개 연산자의 반환 참조.
		 */
		CThreadSync& operator=(const CThreadSync&);

		GSGuard<T>* m_Owner;
	};

	friend class CThreadSync;

	/**
	 * @brief 인스턴스 전용 잠금을 초기화합니다.
	 */
	GSGuard() {}
	// 객체를 복사해도 락은 복사하지 않고 새로 만든다 (CRITICAL_SECTION은 복사 불가)
	/**
	 * @brief 복사 생성 시 기존 락 상태를 복사하지 않고 새 인스턴스 전용 잠금을 생성합니다.
	 *
	 * @note `CRITICAL_SECTION`은 복사할 수 없으므로 복사본은 독립된 새 잠금을 보유합니다.
	 */
	GSGuard(const GSGuard&) {}
	/**
	 * @brief 복사 대입 시 잠금 상태를 변경하지 않고 자기 자신의 참조를 반환합니다.
	 *
	 * @return 현재 `GSGuard` 인스턴스에 대한 참조.
	 */
	GSGuard& operator=(const GSGuard&) { return *this; }

protected:
	/**
	 * @brief 인스턴스가 소유한 잠금을 정리하는 보호 소멸자입니다.
	 */
	~GSGuard() {}

private:
	CGSLock mSync;
};

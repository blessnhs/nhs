#pragma  once
#include <new>
#include <boost/shared_ptr.hpp>
#include <boost/pool/object_pool.hpp>
#include <boost/pool/pool.hpp>
#include <boost/bind.hpp>


/**
 * @brief Boost 오브젝트 풀을 사용하여 T 타입 객체를 생성하고 커스텀 삭제자로 자동 반환하는 팩토리 템플릿 클래스입니다.
 *
 * @note 기본 특수화(MultiThread = false)는 단일 스레드 환경을 전제로 하며 별도의 동기화를 수행하지 않습니다.
 */
template<typename T,bool MultiThread = false>
class GSFactory 
{
public:
	/**
	 * @brief GSFactory 객체를 생성하고 할당 카운트를 0으로 초기화합니다.
	 */
	GSFactory()
	{
		m_AllocCount = 0;
	}

	/**
	 * @brief GSFactory 객체를 소멸합니다.
	 */
	~GSFactory() 
	{
	}

	/**
	 * @brief 오브젝트 풀에서 새 T 객체를 할당하여 반환합니다.
	 *
	 * @return 풀에서 생성된 T 객체의 shared_ptr.
	 */
	boost::shared_ptr<T> Create()
	{
		return alloc();
	}

	/**
	 * @brief 오브젝트 풀에서 새 T 객체를 할당하여 반환합니다.
	 *
	 * @return 풀에서 생성된 T 객체의 shared_ptr.
	 */
	boost::shared_ptr<T> Malloc()
	{
		return alloc();		// [LOCKFIX] 이전: return Malloc(); (무한 재귀)
	}

	/**
	 * @brief 오브젝트 풀에서 T 객체를 생성하고 참조 해제 시 풀로 반환되는 shared_ptr을 생성합니다.
	 *
	 * @return Destroy 삭제자가 바인딩된 T 객체의 shared_ptr.
	 */
	boost::shared_ptr<T> alloc()
	{
		m_AllocCount++;

		return boost::shared_ptr<T> (
			m_allocator.construct(),
			boost::bind(&GSFactory::Destroy,this,_1));
	}

private:

	void Destroy(T *point)
	{
		m_allocator.destroy(point);

		m_AllocCount--;
	}

	boost::object_pool<T> m_allocator;
	int  m_AllocCount;
};

// [LOCKFIX] 2026-11-26 멀티스레드용 팩토리
//  - 이전: GSGuard<GSFactory> 정적(전역) 락 + boost::object_pool
//          * Create() -> alloc() 이중 잠금
//          * Malloc() 무한 재귀
//          * object_pool::destroy()는 ordered_free()라서 free list 길이에 비례하는 O(N) 탐색을 락 안에서 수행
//          * T의 소멸자가 락을 잡은 채 실행됨 (소멸자 체인에서 다른 락을 잡으면 순서 역전 위험)
//  - 변경: 팩토리 객체마다 SRWLOCK 하나, boost::pool<>의 O(1) free 사용,
//          생성자/소멸자는 락 밖에서 실행하고 락은 메모리 블록을 얻고 돌려줄 때만 잡는다.
//  - 주의: boost::pool<>은 해제되지 않은 객체의 소멸자를 풀 소멸 시 호출하지 않는다
//          (프로세스 종료 시 남아 있는 객체의 소멸자는 실행되지 않음).
/**
 * @brief SRWLOCK과 boost::pool<>을 사용하여 스레드 안전한 O(1) 할당/해제를 제공하는 멀티스레드 팩토리 특수화 클래스입니다.
 *
 * @note 생성자와 소멸자는 락 외부에서 실행되며, 팩토리 소멸 시 아직 반환되지 않은 객체의 소멸자는 자동 호출되지 않습니다.
 */
template<typename T>
class GSFactory<T,true>
{
public:
	/**
	 * @brief 멀티스레드용 GSFactory 객체를 생성하고 풀과 SRWLOCK을 초기화합니다.
	 */
	GSFactory()
		: m_allocator(sizeof(T))
		, m_AllocCount(0)
	{
		InitializeSRWLock(&m_Lock);
	}

	/**
	 * @brief GSFactory 객체를 소멸합니다.
	 */
	~GSFactory() 
	{
	}

	/**
	 * @brief 스레드 안전한 풀에서 새 T 객체를 할당하여 반환합니다.
	 *
	 * @return 풀에서 생성된 T 객체의 shared_ptr.
	 */
	boost::shared_ptr<T> Create()
	{
		return alloc();
	}

	/**
	 * @brief 스레드 안전한 풀에서 새 T 객체를 할당하여 반환합니다.
	 *
	 * @return 풀에서 생성된 T 객체의 shared_ptr.
	 */
	boost::shared_ptr<T> Malloc()
	{
		return alloc();
	}

	/**
	 * @brief 락 보호 하에 메모리 블록을 확보한 뒤 락 밖에서 T 생성자를 호출하여 shared_ptr을 반환합니다.
	 *
	 * @return Destroy 삭제자가 바인딩된 T 객체의 shared_ptr.
	 * @note 메모리 확보 실패 시 std::bad_alloc을 던지며, 생성자 예외 발생 시 확보한 블록을 즉시 반환한 뒤 예외를 재전파합니다.
	 */
	boost::shared_ptr<T> alloc()
	{
		void* mem = NULL;

		AcquireSRWLockExclusive(&m_Lock);
		mem = m_allocator.malloc();
		if (mem != NULL)
			++m_AllocCount;
		ReleaseSRWLockExclusive(&m_Lock);

		if (mem == NULL)
			throw std::bad_alloc();

		T* obj = NULL;
		try
		{
			obj = new (mem) T();
		}
		catch (...)
		{
			Release(mem);
			throw;
		}

		// shared_ptr 제어 블록 할당이 실패하면 boost가 deleter(Destroy)를 호출해 준다.
		return boost::shared_ptr<T> (obj, boost::bind(&GSFactory::Destroy, this, _1));
	}

	/**
	 * @brief 현재 풀에서 할당되어 해제되지 않은 객체 개수를 스레드 안전하게 반환합니다.
	 *
	 * @return 현재 활성 상태인 할당 객체 개수.
	 */
	int GetAllocCount()
	{
		AcquireSRWLockShared(&m_Lock);
		int count = m_AllocCount;
		ReleaseSRWLockShared(&m_Lock);
		return count;
	}

private:
	GSFactory(const GSFactory&);
	GSFactory& operator=(const GSFactory&);

	void Destroy(T *point)
	{
		if (point == NULL)
			return;

		point->~T();		// 락 밖에서 소멸자 실행
		Release(point);
	}

	void Release(void* mem)
	{
		AcquireSRWLockExclusive(&m_Lock);
		m_allocator.free(mem);	// 정렬하지 않는 free -> O(1)
		--m_AllocCount;
		ReleaseSRWLockExclusive(&m_Lock);
	}

	SRWLOCK					m_Lock;
	boost::pool<>			m_allocator;
	int						m_AllocCount;
};

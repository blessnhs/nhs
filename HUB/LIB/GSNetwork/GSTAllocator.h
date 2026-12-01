#pragma once
#include <boost/pool/object_pool.hpp>

#include "GSFactory.h"
#include "./IMessage.h"
#include "TemplateStrategyPattern.h"

/**
 * @brief 타입별 정적 팩토리 풀과 Boost 오브젝트 풀을 관리하는 템플릿 할당기 클래스입니다.
 */
class GSTAllocator
{
public:
	/**
	 * @brief GSTAllocator 객체를 생성합니다.
	 */
	GSTAllocator(void);

	/**
	 * @brief GSTAllocator 객체를 소멸합니다.
	 */
	~GSTAllocator(void);


	/**
	 * @brief 지정한 타입 T의 객체를 타입별 정적 팩토리 풀에서 할당합니다.
	 *
	 * @return 팩토리 풀에서 할당된 T 타입 객체의 shared_ptr.
	 * @note 내부적으로 동기화가 활성화된 정적 GSFactory<T, true> 풀을 사용합니다.
	 */
	template<class T>
	boost::shared_ptr<T> Create()
	{
		return GetFactoryPool<T>().alloc();
	}

	/**
	 * @brief 지정한 타입 T에 대해 현재 해제되지 않고 사용 중인 할당 개수를 반환합니다.
	 *
	 * @return 타입 T 팩토리 풀의 현재 활성 할당 개수.
	 */
	template<class T>
	int GetOutstandingAllocations()
	{
		return GetFactoryPool<T>().GetAllocCount();
	}

	/**
	 * @brief 템플릿 클래스 U<N>의 객체를 정적 팩토리 풀에서 할당합니다.
	 *
	 * @return 팩토리 풀에서 할당된 U<N> 타입 객체의 shared_ptr.
	 * @note 내부적으로 함수 내 정적 GSFactory<U<N>, true> 풀을 사용합니다.
	 */
	template< template <class T> class U,class N>
	boost::shared_ptr<U<N>> Create()
	{
		static GSFactory<U<N>,true>	m_Pool;
		return m_Pool.alloc();
	}

	/**
	 * @brief 지정한 타입 T에 대한 정적 Boost 오브젝트 풀 참조를 반환합니다.
	 *
	 * @return 타입 T 전용 boost::object_pool<T> 정적 인스턴스 참조.
	 */
	template<class T>
	boost::object_pool<T>& GetObjectPool()
	{
		static boost::object_pool<T> obj_pool;
		return obj_pool;
	}

private:
	template<class T>
	static GSFactory<T, true>& GetFactoryPool()
	{
		static GSFactory<T, true> pool;
		return pool;
	}
};


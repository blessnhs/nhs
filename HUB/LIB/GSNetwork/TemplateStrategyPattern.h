#pragma once

#include "TypeList.h"

/**
 * @brief operator new를 사용하여 T 타입 객체를 동적 생성하는 생성 정책 구조체입니다.
 */
template<class T>
struct OpNewCreator
{
	/**
	 * @brief operator new를 통해 새 T 객체를 생성하여 반환합니다.
	 *
	 * @return 동적 할당된 T 객체 포인터.
	 */
	static T *Create()
	{
		return new T;
	}
protected:
	/**
	 * @brief 정책 기반 상속에서만 소멸할 수 있도록 보호된 소멸자입니다.
	 */
	~OpNewCreator() {}
};

/**
 * @brief std::malloc과 placement new를 사용하여 T 타입 객체를 생성하는 생성 정책 구조체입니다.
 */
template<class T>
struct MallocCreator
{
	/**
	 * @brief std::malloc으로 메모리를 할당한 뒤 placement new로 T 객체를 생성하여 반환합니다.
	 *
	 * @return 생성된 T 객체 포인터. 메모리 할당 실패 시 0(NULL)을 반환합니다.
	 */
	static T* Create()
	{
		void *buf = std::malloc(sizeof(T));
		if(!buf) return 0;

		return new(buf) T ;
	}
};

/**
 * @brief 멀티스레드용 정적 GSFactory 풀을 통해 T 타입 객체의 shared_ptr을 생성하는 정책 구조체입니다.
 */
template<class T>
struct GSCreator
{
	/**
	 * @brief 정적 GSFactory<T, true> 풀에서 새 T 객체를 할당하여 반환합니다.
	 *
	 * @return 팩토리 풀에서 할당된 T 객체의 shared_ptr.
	 */
	boost::shared_ptr<T> Create()
	{
	    static GSFactory<T,true>		m_Pool;
		return m_Pool.alloc();
	}

};

/**
 * @brief 인자를 받는 오버로드 형태로 정적 Boost 오브젝트 풀에서 T 메모리를 할당하는 정책 구조체입니다.
 */
template<class T>
struct GSCreatorArgument
{
	/**
	 * @brief 정적 boost::object_pool<T>에서 T 크기의 원시 메모리 블록을 할당하여 반환합니다.
	 *
	 * @param _name 타입 추론 또는 오버로드 구분용 인자(내부 구현에서는 사용하지 않음).
	 * @return 오브젝트 풀에서 할당된 T 포인터(생성자는 호출되지 않음).
	 */
	T* Create(T _name)
	{
		static boost::object_pool<T>	m_Pool;
		return m_Pool.malloc();
	}

};

/**
 * @brief Type2Type<T> 태그 디스패치를 이용해 정적 Boost 오브젝트 풀에서 T 메모리를 할당하는 정책 구조체입니다.
 */
template<class T>
struct TCreate
{
	/**
	 * @brief 정적 boost::object_pool<T>에서 T 크기의 원시 메모리 블록을 할당하여 반환합니다.
	 *
	 * @return 오브젝트 풀에서 할당된 T 포인터(생성자는 호출되지 않음).
	 * @note Type2Type<T> 무명 매개변수를 타입 디스패치 태그로 사용합니다.
	 */
	T *Create(Type2Type<T>)
	{
		static boost::object_pool<T>	m_Pool;
		return m_Pool.malloc();
	}
};

#pragma once

#include "Lock.h"

namespace GSNetwork	{	namespace GSMemPool	{	

/**
 * @brief 고정 크기 블록 프리리스트 기반의 클래스 단위 메모리 풀 템플릿 클래스입니다.
 *
 * @note operator new/delete가 static이므로 클래스 단위 static 락(mPoolSync)으로 스레드 동기화를 수행합니다.
 */
template <class T, int ALLOC_BLOCK_SIZE = 500>
class GSMemPool	// [LOCKFIX] operator new/delete가 static이라 클래스 단위 static 락을 따로 둔다
{

public:
	/**
	 * @brief 메모리 풀에서 T 크기의 메모리 블록 하나를 할당하여 반환합니다.
	 *
	 * @param allocLength 할당 요청 바이트 크기 (sizeof(T)와 일치해야 함).
	 * @return 할당된 메모리 블록의 포인터.
	 * @note 프리리스트가 비어 있으면 ALLOC_BLOCK_SIZE 개수만큼 새 블록을 일괄 할당합니다.
	 */
	static VOID* operator new(std::size_t allocLength)
	{
		PoolSync Sync;

		assert(sizeof(T) == allocLength);
		assert(sizeof(T) >= sizeof(UCHAR*));

		if (!mFreePointer)
			allocBlock();

		UCHAR *ReturnPointer = mFreePointer;
		mFreePointer = *reinterpret_cast<UCHAR**>(ReturnPointer);

		return ReturnPointer;
	}

	/**
	 * @brief 사용이 끝난 메모리 블록을 메모리 풀의 프리리스트로 반환합니다.
	 *
	 * @param deletePointer 풀에 반환할 메모리 블록 포인터.
	 * @note 실제 힙 해제를 수행하지 않고 프리리스트 헤드에 다시 연결합니다.
	 */
	static VOID	operator delete(VOID* deletePointer)
	{
		PoolSync Sync;

		*reinterpret_cast<UCHAR**>(deletePointer) = mFreePointer;
		mFreePointer = static_cast<UCHAR*>(deletePointer);
	}

private:
	static VOID	allocBlock()
	{
		mFreePointer		= new UCHAR[sizeof(T) * ALLOC_BLOCK_SIZE];

		UCHAR **Current = reinterpret_cast<UCHAR **>(mFreePointer);
		UCHAR *Next		= mFreePointer;

		for (INT i=0;i<ALLOC_BLOCK_SIZE-1;++i)
		{
			Next		+= sizeof(T);
			*Current	= Next;
			Current		= reinterpret_cast<UCHAR**>(Next);
		}

		*Current = 0;
	}

private:
	static UCHAR	*mFreePointer;
	static CGSLock	mPoolSync;

	/**
	 * @brief 메모리 풀 정적 락의 RAII 잠금/해제를 수행하는 내부 동기화 구조체입니다.
	 */
	struct PoolSync
	{
		/**
		 * @brief 생성 시 메모리 풀 정적 락에 진입합니다.
		 */
		PoolSync()  { mPoolSync.Enter(); }

		/**
		 * @brief 소멸 시 메모리 풀 정적 락을 해제합니다.
		 */
		~PoolSync() { mPoolSync.Leave(); }
	};

protected:
	/**
	 * @brief GSMemPool 파생 클래스에서만 소멸할 수 있도록 보호된 소멸자입니다.
	 */
	~GSMemPool()
	{
	}
};

template <class T, int ALLOC_BLOCK_SIZE>
UCHAR* GSMemPool<T, ALLOC_BLOCK_SIZE>::mFreePointer;

template <class T, int ALLOC_BLOCK_SIZE>
CGSLock GSMemPool<T, ALLOC_BLOCK_SIZE>::mPoolSync;

}	}
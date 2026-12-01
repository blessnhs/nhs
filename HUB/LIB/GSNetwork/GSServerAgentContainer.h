#pragma once

#include "GSClient.h"

namespace GSNetwork	{	
	
/**
 * @brief 서버 간 연결을 등록·제거·조회하는 컨테이너 인터페이스입니다.
 */
class IServerContainer
{
public:
	/**
	 * @brief 컨테이너 인터페이스의 기본 생성자입니다.
	 */
	IServerContainer()	 {}

	/**
	 * @brief 컨테이너 인터페이스의 기본 소멸자입니다.
	 */
	~IServerContainer() {}

	/**
	 * @brief 지정한 키에 서버 세션을 등록합니다.
	 *
	 * @param pObj 등록할 서버 세션의 GSClient 공유 참조.
	 * @param Key 서버 세션을 식별하는 키 값.
	 * @return 등록에 성공하면 true, 실패하면 false를 반환합니다.
	 */
	virtual bool Add(GSCLIENT_PTR pObj,DWORD Key) = 0;

	/**
	 * @brief 지정한 키의 서버 세션을 제거합니다.
	 *
	 * @param Key 제거할 서버 세션의 키 값.
	 * @return 제거에 성공하면 true, 대상 키가 없으면 false를 반환합니다.
	 */
	virtual bool Del(DWORD Key) = 0;

	/**
	 * @brief 지정한 ID에 대응하는 서버 세션을 조회합니다.
	 *
	 * @param Id 조회할 서버 세션의 ID(키).
	 * @return 조회된 서버 세션 공유 참조. 없으면 빈 포인터를 반환합니다.
	 */
	virtual GSCLIENT_PTR Search(DWORD Id) = 0;
};

}	
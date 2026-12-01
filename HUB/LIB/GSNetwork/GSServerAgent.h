#pragma once

#include <concurrent_unordered_map.h>

#include "IManager.h"
#include "GSServerAgentContainer.h"
#include "SingleTonHolder.h"
#include "GSClient.h"

namespace GSNetwork	{	
		
/**
 * @brief 서버 간 연결의 GSClient 공유 참조를 키(ID)로 보관하는 싱글톤 컨테이너입니다.
 */
class GSServerAgent : public IServerContainer , public Singleton<GSServerAgent>
{
public:
	/**
	 * @brief 서버 연결 컨테이너를 생성합니다.
	 */
	GSServerAgent(void);

	/**
	 * @brief 서버 연결 컨테이너를 소멸합니다.
	 */
	~GSServerAgent(void);

	/**
	 * @brief 지정한 키에 서버 세션을 등록합니다.
	 *
	 * @param pObj 등록할 서버 세션의 GSClient 공유 참조.
	 * @param Key 서버 세션을 식별하는 키 값.
	 * @return 키가 맵에 없어 등록에 성공하면 true, 이미 키가 존재하면 false를 반환합니다.
	 * @note Del()은 키를 지우지 않고 NULL만 대입하므로 한 번 등록되었던 키로 다시 Add()하면 false를 반환합니다.
	 */
	bool Add(GSCLIENT_PTR pObj,DWORD Key);

	/**
	 * @brief 지정한 키에 연결된 서버 세션 참조를 제거합니다.
	 *
	 * @param Key 제거할 서버 세션의 키 값.
	 * @return 해당 키가 맵에 존재하여 참조를 NULL로 비웠으면 true, 키가 없으면 false를 반환합니다.
	 */
	bool Del(DWORD Key);

	/**
	 * @brief 지정한 ID에 등록된 서버 세션을 조회합니다.
	 *
	 * @param Id 조회할 서버 세션의 ID(키).
	 * @return 등록된 GSClient 공유 참조. 키가 없거나 제거된 슬롯이면 빈 포인터를 반환합니다.
	 */
	GSCLIENT_PTR Search(DWORD Id);

	concurrency::concurrent_unordered_map<DWORD, GSCLIENT_PTR> m_ServerMap;
};

}	

#define AGT_SVR Singleton<GSServerAgent>::Instance()
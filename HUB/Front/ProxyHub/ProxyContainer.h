#pragma once

#include <mutex>
#include <unordered_map>
#include "Lock.h"
#include "SRWLock.h"

/**
 * @brief Front 서버에서 HUB 서버로 연결되는 프록시 세션 풀을 관리하는 싱글톤 컨테이너 클래스입니다.
 *
 * @note 내부 맵 접근은 SRWLock으로 보호되며, 재연결 시도는 CGSLock으로 직렬화됩니다.
 */
class ProxyHubContainer : public IContainer<GSCLIENT_PTR>, public Singleton<ProxyHubContainer>
{
public:

	/**
	 * @brief ProxyHubContainer 인스턴스를 생성합니다.
	 */
	ProxyHubContainer(void);

	/**
	 * @brief ProxyHubContainer 인스턴스를 소멸합니다.
	 */
	~ProxyHubContainer(void);

	/**
	 * @brief 프록시 세션을 컨테이너에 등록합니다.
	 *
	 * @param pObj 등록할 HUB 프록시 세션 포인터.
	 * @return 등록에 성공하면 true, pObj가 NULL이면 false를 반환합니다.
	 */
	virtual bool Add(GSCLIENT_PTR& pObj);

	/**
	 * @brief 지정한 프록시 세션을 컨테이너에서 제거합니다.
	 *
	 * @param pObj 제거할 HUB 프록시 세션 포인터.
	 * @return 동일 인스턴스가 존재하여 제거했으면 true, 대상이 없거나 불일치하면 false를 반환합니다.
	 */
	virtual bool Del(GSCLIENT_PTR& pObj);

	/**
	 * @brief 세션 ID로 등록된 HUB 프록시 세션을 조회합니다.
	 *
	 * @param Id 조회할 프록시 세션의 식별자.
	 * @return 일치하는 세션 포인터. 없으면 빈 GSCLIENT_PTR을 반환합니다.
	 */
	virtual GSCLIENT_PTR Search(INT64 Id);

	/**
	 * @brief 미연결 상태인 HUB 프록시 세션들에 대해 TCP 연결 및 IOCP 수신 초기화를 시도합니다.
	 *
	 * @note 이미 다른 스레드가 연결 시도를 수행 중이면 대기하지 않고 즉시 반환하며,
	 *       TCP 연결 실패 시 해당 호출에서 남은 세션의 추가 연결 시도를 중단합니다.
	 */
	void TryConnect();
	void ConfirmVersionProbe(const GSCLIENT_PTR& client);
	static constexpr DWORD VersionProbeSid = MAXDWORD;

	/**
	 * @brief 지정한 개수만큼 새 HUB 프록시 세션을 할당하고 HubProcess 핸들러를 설정해 등록합니다.
	 *
	 * @param Count 생성할 프록시 세션 개수 (기본값 1).
	 * @param connectNow 생성 직후 TryConnect()를 즉시 호출할지 여부 (기본값 false).
	 */
	void Create(INT Count = 1, bool connectNow = false);

	/**
	 * @brief 클라이언트 ID를 기준으로 현재 연결된 HUB 프록시 세션 중 하나를 결정론적으로 선택합니다.
	 *
	 * @param id 분배 기준으로 사용할 클라이언트 세션 ID.
	 * @return 선택된 연결 상태의 HUB 프록시 세션 포인터. 연결된 HUB가 없으면 빈 GSCLIENT_PTR을 반환합니다.
	 * @note 연결된 세션들을 세션 ID 오름차순으로 정렬한 뒤 `id % connected.size()` 인덱스를 선택합니다.
	 */
	GSCLIENT_PTR GetHub(unsigned long id);

	/**
	 * @brief 현재 연결된 상태의 HUB 프록시 세션이 하나 이상 존재하는지 확인합니다.
	 *
	 * @return 연결된 HUB 프록시가 있으면 true, 없으면 false를 반환합니다.
	 */
	bool HasConnectedHub();

private:
	struct Probe
	{
		ULONGLONG next = 0;
		ULONGLONG deadline = 0;
		bool ready = false;
	};
	void CheckVersionProbe(const GSCLIENT_PTR& client);
	std::unordered_map<int, Probe> m_Probes;
	SRWLock m_ProxyLock;
	CGSLock m_ConnectLock;
	std::unordered_map<int, GSCLIENT_PTR> m_Proxy_Map;
};

#define PROXYHUB Singleton<ProxyHubContainer>::Instance()
#pragma once

#include "IGSContainer.h"
#include "./Player.h"

#include <boost/pool/object_pool.hpp>
#include <boost/shared_ptr.hpp>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "SRWLock.h"
#include "TemplateStrategyPattern.h"


typedef boost::shared_ptr<Player> PlayerPtr;

using namespace std;

/**
 * @brief 접속 플레이어 맵과 3단 비동기 로그인 대기 명단을 스레드 안전하게 관리하는 템플릿 컨테이너 클래스입니다.
 */
template<template<class T> class CreationPolicy>
class PlayerContainer : public IContainer<PlayerPtr>, public CreationPolicy<Player>
{
public:
	/**
	 * @brief PlayerContainer 인스턴스를 생성합니다.
	 */
	PlayerContainer();

	/**
	 * @brief PlayerContainer 인스턴스를 소멸합니다.
	 */
	~PlayerContainer();

	/**
	 * @brief CreationPolicy를 통해 새 Player 객체를 생성합니다.
	 *
	 * @return 새로 생성된 Player 스마트 포인터.
	 */
	PlayerPtr Create();

	/**
	 * @brief 새 고유 ID를 발급해 플레이어에 설정한 뒤 m_PlayerMap에 등록합니다.
	 *
	 * @param pObj 등록할 플레이어 스마트 포인터 참조.
	 * @return 등록 완료 후 항상 true를 반환합니다.
	 */
	bool Add(PlayerPtr &pObj);

	/**
	 * @brief m_PlayerMap에서 지정한 플레이어를 제거합니다.
	 *
	 * @param pObj 제거할 플레이어 스마트 포인터 참조.
	 * @return 제거에 성공하면 true, 맵에 존재하지 않으면 false를 반환합니다.
	 */
	bool Del(PlayerPtr &pObj);

	/**
	 * @brief 새 ID를 발급하지 않고 플레이어의 기존 ID를 키로 m_PlayerMap에 등록합니다.
	 *
	 * @param pObj 등록할 플레이어 스마트 포인터 참조.
	 * @return 등록 완료 후 항상 true를 반환합니다.
	 */
	bool Add2(PlayerPtr& pObj);

	/**
	 * @brief m_PlayerMap에서 지정한 플레이어를 제거합니다.
	 *
	 * @param pObj 제거할 플레이어 스마트 포인터 참조.
	 * @return 제거에 성공하면 true, 맵에 존재하지 않으면 false를 반환합니다.
	 */
	bool Del2(PlayerPtr& pObj);

	/**
	 * @brief 플레이어 고유 ID로 m_PlayerMap에서 플레이어를 조회합니다.
	 *
	 * @param Id 검색할 플레이어 고유 ID.
	 * @return 일치하는 PlayerPtr. 존재하지 않으면 빈 PlayerPtr를 반환합니다.
	 */
	PlayerPtr Search(INT64 Id);

	/**
	 * @brief 계정 플랫폼 ID(FlatformId)로 플레이어를 검색합니다.
	 *
	 * @param flatformid 검색할 플랫폼 ID 문자열.
	 * @return 일치하는 PlayerPtr. 존재하지 않으면 빈 PlayerPtr를 반환합니다.
	 */
	PlayerPtr Search(string flatformid);

	/**
	 * @brief 페어 소켓 세션 ID(GetPair())가 일치하는 플레이어를 검색합니다.
	 *
	 * @param Id 검색할 페어 소켓 세션 ID.
	 * @return 일치하는 PlayerPtr. 존재하지 않으면 빈 PlayerPtr를 반환합니다.
	 */
	PlayerPtr SearchBySocketId(DWORD Id);

	/**
	 * @brief 지정한 채널 안에서 기기 고유 ID(MachineId)가 일치하는 플레이어를 검색합니다.
	 *
	 * @param channel 검색할 채널 ID. 같은 기기라도 채널(앱)이 다르면 서로 다른 플레이어입니다.
	 * @param Id 검색할 기기 고유 ID 문자열.
	 * @return 일치하는 PlayerPtr. 존재하지 않으면 빈 PlayerPtr를 반환합니다.
	 */
	PlayerPtr SearchByMachineId(DWORD channel, const std::string& Id);

	/**
	 * @brief 지정한 채널 안에서만 플레이어 고유 ID로 검색합니다. 다른 채널의 플레이어면 빈 포인터를 반환합니다.
	 */
	PlayerPtr SearchInChannel(DWORD channel, INT64 Id);

	/**
	 * @brief 지정한 채널에 접속한 모든 플레이어의 복사본을 반환합니다.
	 */
	std::vector<PlayerPtr> ChannelPlayers(DWORD channel);

	/**
	 * @brief 지정한 채널의 접속자 수를 반환합니다.
	 */
	int CountInChannel(DWORD channel);


	/**
	 * @brief Front 프록시 ID와 Front 유저 세션 ID가 모두 일치하는 플레이어를 검색합니다.
	 *
	 * @param FrontId 검색할 Front 프록시 소켓 ID.
	 * @param FrontSid 검색할 Front 유저 세션 ID.
	 * @return 일치하는 PlayerPtr. 존재하지 않으면 빈 PlayerPtr를 반환합니다.
	 */
	PlayerPtr Search(DWORD FrontId,DWORD FrontSid);

	/** @brief 채널별 기기 키. 같은 폰의 여러 앱이 같은 기기 ID 를 써도 서로 밀어내지 않게 한다. */
	static std::string MachineKey(DWORD channel, const std::string& machineId)
	{
		return std::to_string(channel) + ":" + machineId;
	}

	/** @brief Combines a HUB proxy link ID and its Front-local client ID. */
	static uint64_t FrontSessionKey(DWORD frontId, DWORD frontSid)
	{
		return (static_cast<uint64_t>(frontId) << 32) | frontSid;
	}

	/**
	 * @brief 지정한 Front 프록시 연결에 속한 대기 중 로그인과 등록된 플레이어를 모두 제거하고 정리합니다.
	 *
	 * @param FrontId 연결이 끊어진 Front 프록시 소켓 ID.
	 * @note 락 밖에서 제거된 각 플레이어에 대해 CleanupPlayer를 호출합니다.
	 */
	void DelPlayerByFrontId(DWORD FrontId);

	/**
	 * @brief 등록된 플레이어 이름 목록, 활성 소켓 수 및 전체 플레이어 수를 콘솔에 출력합니다.
	 */
	void Print();

	/**
	 * @brief 전체 플레이어의 생존 시간(5분 초과)과 페어 세션 유효성을 점검하여 비정상 세션을 정리합니다.
	 *
	 * @note 5분 이상 무응답 세션은 제거·정리 후 Front로 CLIENT_KICK을 전송합니다.
	 */
	VOID CheckUserList();

	/**
	 * @brief 내부 원자 카운터를 1 증가시키고 증가 전 값을 플레이어 고유 ID로 반환합니다.
	 *
	 * @return 새로 발급된 플레이어 정수 ID.
	 */
	int GetIncId() {return intAtomic.fetch_add(1);}

	/**
	 * @brief 현재 m_PlayerMap에 등록된 전체 플레이어 수를 반환합니다.
	 *
	 * @return 접속 중인 플레이어 수.
	 */
	int Count();

	/**
	 * @brief 등록된 모든 플레이어의 Front 페어 세션으로 Protobuf 메시지를 브로드캐스트합니다.
	 *
	 * @param MSG 전송할 Protobuf 메시지 객체.
	 */
	template<class TYPE>
	VOID BroadCast(TYPE MSG);

	/**
	 * @brief 지정한 채널에서 DB 계정 인덱스(INDEX)와 일치하는 모든 플레이어 세션으로 Protobuf 메시지를 전송합니다.
	 *
	 * @param MSG 전송할 Protobuf 메시지 객체.
	 * @param INDEX 수신 대상 계정의 DB 고유 인덱스.
	 */
	template<class TYPE>
	VOID BroadCast(TYPE MSG, INT64 INDEX, DWORD channel);

	/**
	 * @brief 지정한 채널에서 이메일 목록(소문자 정규화 비교)에 해당하는 접속 세션으로 Protobuf 메시지를 전송합니다 (가족 공유 알림용).
	 */
	template<class TYPE>
	VOID BroadCastByEmails(TYPE MSG, const std::vector<std::string>& emails, DWORD channel);

	/**
	 * @brief RTDN 웹훅 / 재검증 결과로 지정 계정의 접속 중인 모든 플레이어 세션의 구독 목록을 갱신하고 최신 플랜을 푸시합니다.
	 */
	void UpdateAccountPurchases(INT64 INDEX, const std::list<std::string>& activePurchases, const std::string& packageName, const std::string& productId);

	/**
	 * @brief 계정 탈퇴 시 해당 계정의 접속 중인 모든 기기 세션을 정리하고 CLIENT_KICK을 전송합니다.
	 */
	void KickAccountSessions(INT64 INDEX, INT64 excludePlayerId, int dbQueueType);

	/**
	 * @brief 비동기 응답 처리를 위한 콜백 진입점입니다.
	 *
	 * @param Data 응답 데이터 포인터.
	 * @note 현재 구현은 비어 있습니다.
	 */
	VOID OnResponse(LPVOID Data);

	/**
	 * @brief 세션의 페어 ID로 플레이어를 찾아 맵에서 제거하고 리소스를 정리합니다.
	 *
	 * @param pSession 연결이 종료된 클라이언트 세션 객체.
	 */
	VOID Disconnect(GSCLIENT_PTR pSession);

	/**
	 * @brief 지정한 플레이어를 맵에서 제거하고 방·DB 로그아웃 정리를 수행합니다.
	 *
	 * @param pPlayer 연결을 종료할 플레이어 스마트 포인터.
	 */
	VOID Disconnect(PlayerPtr pPlayer);

	/*
	frontSid = Front에 붙은 유저 개인 번호(수신자 식별)
	frontId = HUB에 붙은 Front 프록시 연결 번호(전송 통로 식별)
	*/

	/**
	 * @brief 비동기 로그인 파이프라인 진입 시 중복 로그인을 차단하고 대기 명단에 새 세대 번호를 등록합니다.
	 *
	 * @param frontSid Front 서버에서 부여한 유저 세션 ID.
	 * @param frontId HUB 서버가 수락한 Front 프록시 소켓 ID.
	 * @return 새로 발급된 세대 번호(1 이상). 이미 대기 중이거나 로그인된 frontSid이면 0을 반환합니다.
	 */
	uint64_t BeginPendingLogin(DWORD frontSid, DWORD frontId);

	/**
	 * @brief 지정한 frontSid와 세대 번호(gen)가 대기 명단에 유효하게 남아 있는지 확인합니다.
	 *
	 * @param frontSid 확인할 Front 유저 세션 ID.
	 * @param gen BeginPendingLogin에서 발급받은 세대 번호.
	 * @return 대기 명단에 존재하고 세대 번호가 일치하면 true, 아니면 false를 반환합니다.
	 */
	bool IsPendingLoginActive(DWORD frontId, DWORD frontSid, uint64_t gen);

	/**
	 * @brief 대기 명단의 항목이 지정한 frontSid와 세대 번호(gen)에 일치할 때만 대기 상태를 취소합니다.
	 *
	 * @param frontSid 취소할 Front 유저 세션 ID.
	 * @param gen BeginPendingLogin에서 발급받은 세대 번호.
	 */
	void CancelPendingLogin(DWORD frontId, DWORD frontSid, uint64_t gen);

	/**
	 * @brief 대기 로그인을 확정하여 m_PendingLoginMap 제거와 m_PlayerMap 등록을 원자적으로 수행합니다.
	 *
	 * @param frontSid 확정할 Front 유저 세션 ID.
	 * @param gen BeginPendingLogin에서 발급받은 세대 번호.
	 * @param pNewPlayer 새로 등록할 플레이어 스마트 포인터 참조(내부에서 고유 ID 부여).
	 * @param outDuplicateByMachine 같은 채널에서 동일한 machineId를 가진 기존 플레이어가 발견되어 제거된 경우 해당 객체가 저장되는 출력 참조.
	 * @return 대기 상태가 유효하여 등록을 완료하면 true, 이미 취소되었거나 세대가 다르면 false를 반환합니다.
	 */
	bool CommitPendingLogin(DWORD frontId, DWORD frontSid, uint64_t gen, PlayerPtr& pNewPlayer, PlayerPtr& outDuplicateByMachine);

	/**
	 * @brief 재접속 시 동일 frontSid 또는 동일 machineId의 기존 플레이어와 대기 로그인을 모두 교체하고 새 플레이어를 등록합니다.
	 *
	 * @param frontSid 재접속한 Front 유저 세션 ID.
	 * @param pNewPlayer 새로 등록할 플레이어 스마트 포인터 참조(내부에서 고유 ID 부여).
	 * @param outReplaced 맵에서 제거된 기존 중복 플레이어 목록이 저장되는 출력 벡터.
	 */
	void ReplacePlayer(DWORD frontSid, PlayerPtr& pNewPlayer, std::vector<PlayerPtr>& outReplaced);

	/**
	 * @brief 지정한 frontSid의 대기 로그인 취소와 m_PlayerMap 내 플레이어 제거를 원자적으로 수행합니다.
	 *
	 * @param frontSid 로그아웃 처리할 Front 유저 세션 ID.
	 * @return m_PlayerMap에서 제거된 플레이어 스마트 포인터 목록.
	 */
	std::vector<PlayerPtr> LogoutByFrontSid(DWORD frontId, DWORD frontSid);

	/**
	 * @brief 플레이어의 페어 세션을 해제하고 참여 방 퇴장 및 DB 로그아웃·방 정리 작업을 비동기 등록합니다.
	 *
	 * @param pPlayer 정리할 플레이어 스마트 포인터.
	 * @param dbQueueType DB 정리 람다를 등록할 DB 워커 큐 타입 (기본값: MSG_TYPE_DB_1).
	 */
	void CleanupPlayer(const PlayerPtr& pPlayer, int dbQueueType = MSG_TYPE_DB_1);

protected:
/*
		1. 문제의 근본 원인 : 로그인은 "3단 비동기 파이프라인"

		유저 1명이 로그인할 때 HUB 내부에서는 작업이 스레드 3개를 차례로 건너뜁니다(LOGIN_PLAYER).

		text
		[로직 스레드]   LOGIN_REQ 수신 → BeginPendingLogin() 호출
		│(PostHttp로 넘김)
		▼
		[HTTP 스레드]   Google OAuth API 호출(외부 네트워크, 수백 ms ~수 초 소요)
		│(PostDB로 넘김)
		▼
		[DB 스레드]     MongoDB ProcedureUserLogin() → GetPurchaseList() → Player 등록

		문제는 LOGIN_REQ를 받은 순간부터 DB 스레드가 끝나는 순간까지, 유저는 아직 m_PlayerMap에 없다는 점입니다.그 공백 동안 다른 스레드에서는 다음과 같은 이벤트가 언제든지 끼어들 수 있습니다.

		유저가 로그인 로딩 중에 앱을 끔 → 로직 스레드에 LOGOUT_CLIENT 도착
		유저가 로그인 버튼을 두 번 누름 → 로직 스레드에 같은 frontSid로 LOGIN_REQ 중복 도착
		Front ↔ HUB 프록시 소켓이 끊어짐 → GSHub::Disconnect → DelPlayerByFrontId 실행
		같은 machineId로 다른 기기가 동시에 로그인 → 두 개의 DB 스레드가 동시에 진입

		PendingLoginInfo는 이 공백 상태를 m_PendingLoginMap[frontSid] = { Gen, FrontId }라는 "대기 명단"으로 관리해서 위 4가지를 모두 안전하게 처리합니다.
*/
	/**
	 * @brief 비동기 로그인 파이프라인 진행 중인 세션의 세대 번호와 소속 Front 프록시 ID를 보관하는 구조체입니다.
	 */
	struct PendingLoginInfo
	{
		uint64_t Gen = 0;
		DWORD FrontId = 0;
	};

	atomic<int> intAtomic = 1;
	std::atomic<uint64_t> m_NextLoginGen{1};
	std::mutex m_PendingLoginLock;
	std::unordered_map<uint64_t, PendingLoginInfo> m_PendingLoginMap;
	SRWLock m_PlayerMapLock;
	std::unordered_map<INT64, PlayerPtr> m_PlayerMap;
	std::unordered_map<uint64_t, PlayerPtr> m_PlayerBySession;
	std::unordered_map<std::string, PlayerPtr> m_PlayerByMachine;	// 키: MachineKey(채널, 기기 ID)
	std::unordered_map<DWORD, std::unordered_map<INT64, PlayerPtr>> m_PlayersByChannel;
	// 색인 키에 채널이 들어가므로 등록 전에 SetChannel 을 끝내고, 등록 후에는 바꾸지 않는다.
	void InsertLocked(const PlayerPtr& player);
	void EraseIndexesLocked(const PlayerPtr& player);

};


/**
 * @brief 전역 PlayerContainer 싱글톤 인스턴스 참조를 반환합니다.
 *
 * @return PlayerContainer<GSCreator> 전역 인스턴스 참조.
 */
extern PlayerContainer<GSCreator> &GetPlayerContainer();

#define PLAYERMGR GetPlayerContainer()

#include "PlayerContainer.hpp"


/*

좀 더 자세히 알려줘

PendingLoginInfo가 실제로 3개 스레드(로직 / HTTP / DB) 사이에서 어떻게 동작하고 어떤 버그들을 막는지 단계별로 풀어서 설명해 드릴게요.

1. 문제의 근본 원인: 로그인은 "3단 비동기 파이프라인"

유저 1명이 로그인할 때 HUB 내부에서는 작업이 스레드 3개를 차례로 건너뜁니다(LOGIN_PLAYER).

text
[로직 스레드]   LOGIN_REQ 수신 → BeginPendingLogin() 호출
	  │ (PostHttp로 넘김)
	  ▼
[HTTP 스레드]   Google OAuth API 호출 (외부 네트워크, 수백 ms ~ 수 초 소요)
	  │ (PostDB로 넘김)
	  ▼
[DB 스레드]     MongoDB ProcedureUserLogin() → GetPurchaseList() → Player 등록

문제는 LOGIN_REQ를 받은 순간부터 DB 스레드가 끝나는 순간까지, 유저는 아직 m_PlayerMap에 없다는 점입니다.
그 공백 동안 다른 스레드에서는 다음과 같은 이벤트가 언제든지 끼어들 수 있습니다.



유저가 로그인 로딩 중에 앱을 끔 → 로직 스레드에 LOGOUT_CLIENT 도착


유저가 로그인 버튼을 두 번 누름 → 로직 스레드에 같은 frontSid로 LOGIN_REQ 중복 도착


Front ↔ HUB 프록시 소켓이 끊어짐 → GSHub::Disconnect → DelPlayerByFrontId 실행


같은 machineId로 다른 기기가 동시에 로그인 → 두 개의 DB 스레드가 동시에 진입



PendingLoginInfo는 이 공백 상태를 m_PendingLoginMap[frontSid] = { Gen, FrontId }라는 "대기 명단"으로 관리해서 위 4가지를 모두 안전하게 처리합니다.

2. 시나리오별 동작 추적
시나리오 A. 정상 로그인


[로직 스레드] BeginPendingLogin




m_PendingLoginMap에 이미 frontSid가 있는지(로그인 진행 중인지) 확인 → 있으면 0 리턴해 중복 요청 차단.


m_PlayerMap에 이미 frontSid가 있는지(이미 로그인 완료된 소켓인지) 확인 → 있으면 0 리턴해 차단.


통과하면 새 세대 번호 Gen = 1 발급 후 m_PendingLoginMap[frontSid] = { Gen=1, FrontId=205 } 저장.




[HTTP 스레드] HubProcess.cpp:308-329




Google API 호출 전/후에 IsPendingLoginActive(frontSid, 1) 검사.


인증 실패(!auth.valid)면 CancelPendingLogin(frontSid, 1)로 대기 명단에서 제거 후 실패 응답 + CLIENT_KICK.




[DB 스레드] HubProcess.cpp:339-383




DB 조회 전 IsPendingLoginActive(frontSid, 1) 재확인.


ProcedureUserLogin 성공 후 CommitPendingLogin(frontSid, 1, pNewPlayer, existClient) 호출:




m_PendingLoginMap에서 {frontSid, Gen=1}을 제거하는 동시에 m_PlayerMap에 pNewPlayer를 삽입합니다.


이때 같은 machineId를 가진 기존 유저가 있으면 같이 빼내서(existClient) 락 밖에서 정리 + CLIENT_KICK을 보냅니다.






시나리오 B. 로그인 도중(HTTP/DB 대기 중) 유저가 끊어진 경우
text
t = 0ms    [로직 스레드]  LOGIN_REQ(frontSid=10) → Pending 등록 { Gen=1, FrontId=205 }
t = 50ms   [HTTP 스레드]  Google OAuth 응답 대기 중...
t = 80ms   [로직 스레드]  유저 종료! LOGOUT_CLIENT(10) 도착
						  → LogoutByFrontSid(10) 호출
						  → m_PendingLoginMap에서 10번 삭제! (m_PlayerMap은 아직 비어있음)
t = 300ms  [HTTP 스레드]  Google OAuth 응답 도착
						  → IsPendingLoginActive(10, Gen=1) == false!
						  → MongoDB조차 타지 않고 즉시 종료 (유령 Player 미생성)

만약 t = 80ms 시점에 이미 DB의 ProcedureUserLogin까지 실행 중이었다면?



t = 300ms에 DB 스레드가 CommitPendingLogin(10, Gen=1, ...)을 호출하지만, 이미 10번이 지워졌으므로 false를 반환합니다.


그러면 HubProcess.cpp:378-383에서 방금 DB에 기록한 CONCURRENTUSER도 db.ProcedureUserLogout(index)로 즉시 롤백하고 끝냅니다.


시나리오 C. 왜 Gen (세대 번호)이 꼭 필요한가? (ABA 문제)

만약 Gen 없이 단순히 std::unordered_set<DWORD> pendingSet으로만 frontSid를 저장했다고 가정해 봅시다.

text
t = 0ms    유저 A (frontSid=10) 로그인 시작      → pendingSet = { 10 }
t = 50ms   유저 A 접속 종료 (LOGOUT_CLIENT)      → pendingSet = { }
t = 60ms   유저 B가 재사용된 frontSid=10으로 로그인 → pendingSet = { 10 }
t = 200ms  느리게 끝난 유저 A의 Google 인증 실패 콜백 도착!
		   → A가 CancelPendingLogin(10) 호출 → 유저 B의 pendingSet { 10 }을 지워버림!!
		   (또는 A가 인증 성공해서 B 자리에 A의 Player를 등록해 버림!!)

Gen을 넣으면 이 문제가 완전히 차단됩니다.

text
t = 0ms    유저 A (frontSid=10) 로그인 시작 → m_PendingLoginMap[10] = { Gen=1 }
t = 50ms   유저 A 종료                      → m_PendingLoginMap[10] 삭제
t = 60ms   유저 B (frontSid=10) 로그인 시작 → m_PendingLoginMap[10] = { Gen=2 }
t = 200ms  유저 A의 옛날 콜백 도착 (자신이 들고 있는 값은 Gen=1)
		   → 맵에 있는 값은 Gen=2 (1 != 2)
		   → CancelPendingLogin(10, 1)도 아무것도 안 지우고,
			 CommitPendingLogin(10, 1)도 false를 반환하고 조용히 폐기!
		   → 유저 B(Gen=2)는 전혀 영향받지 않음!
시나리오 D. CommitPendingLogin과 LogoutByFrontSid가 정확히 동시에 실행되면?

가장 까다로운 동시성 지점은 "DB 스레드가 막 Player를 등록하려는 찰나(1마이크로초 차이)에 로직 스레드에 LOGOUT_CLIENT가 들어오는 순간"입니다.

만약 Pending 삭제와 PlayerMap 삽입을 별도 락으로 나누면 이런 틈새가 생깁니다:



DB 스레드: Pending 확인 통과 → Pending 삭제 → (락 풀림)


로직 스레드: LOGOUT_CLIENT 실행 → Pending에도 없고 PlayerMap에도 없네? 그냥 종료!


DB 스레드: 이제 PlayerMap에 Player 삽입 → 영원히 남는 유령 Player 탄생!



이를 막기 위해 CommitPendingLogin과 LogoutByFrontSid는 둘 다 똑같은 순서로 2개 락을 연속으로 잡습니다:

text
락 순서 (항상 고정 → 데드락 불가):
  1) m_PendingLoginLock 획득
  2) m_PlayerMapLock 획득

이렇게 되면 두 스레드 중 무조건 한쪽이 완전히 끝난 뒤에 다른 쪽이 실행됩니다.



경우 1 (LogoutByFrontSid가 1나노초 먼저 락 획득):




m_PendingLoginMap에서 frontSid 삭제 완료.


직후 들어온 CommitPendingLogin은 Pending이 없는 걸 보고 false 반환 → DB 롤백 후 종료.




경우 2 (CommitPendingLogin이 1나노초 먼저 락 획득):




Pending 삭제 + m_PlayerMap 삽입까지 한 번에 완료.


직후 들어온 LogoutByFrontSid는 m_PlayerMap에서 방금 삽입된 Player를 정확히 찾아 삭제 + CleanupPlayer 실행.





어느 쪽이 먼저 실행되든 유령 유저가 생길 틈새가 0%입니다.

시나리오 E. 왜 FrontId도 함께 저장하는가?

유저 1명이 끊어질 때는 LOGOUT_CLIENT 패킷에 frontSid가 들어오지만, Front 서버가 죽거나 Front↔HUB 프록시 TCP 연결이 끊어질 때는 LOGOUT_CLIENT 패킷 자체가 올 수 없고 HUB의 GSHub::Disconnect만 호출됩니다.

이때 HUB가 아는 정보는 끊어진 프록시 소켓 ID(FrontId)뿐입니다.
DelPlayerByFrontId가 m_PendingLoginMap을 순회하면서 iter->second.FrontId == FrontId인 항목을 전부 지워버리기 때문에, 그 프록시 링크를 통해 로그인 대기 중이던 유저들도 한꺼번에 취소됩니다.

3. 관련 함수 한눈에 보기
함수	호출 시점 / 스레드	역할
BeginPendingLogin	LOGIN_REQ 수신 (로직 스레드)	중복 로그인 차단 + {Gen, FrontId} 등록
IsPendingLoginActive	HTTP 전/후, DB 전 (HTTP/DB 스레드)	이미 끊긴 유저면 불필요한 HTTP/DB 작업 조기 중단
CancelPendingLogin	Google 인증 실패 / DB 에러 시	내 Gen과 일치할 때만 대기 명단에서 제거
CommitPendingLogin	DB 로그인 성공 직후 (DB 스레드)	대기 명단 → m_PlayerMap 원자적 이동 (+ 중복 machineId 추출)
LogoutByFrontSid	LOGOUT_CLIENT 수신 (로직 스레드)	대기 중 로그인 취소 + 등록된 Player 전부 제거를 원자적 수행
DelPlayerByFrontId	Front 프록시 단절 시 (GSHub::Disconnect)	해당 FrontId의 대기 중 로그인 일괄 취소 + 기존 Player 전부 정리

	uint64_t BeginPendingLogin(DWORD frontSid, DWORD frontId);

(DWORD frontSid, DWORD frontId 2변수 의미를 알려줘

두 변수는 HUB 서버 입장에서 "어느 통로(frontId)를 통해 들어온 어느 유저(frontSid)인가"를 구분하는 ID입니다.

text
[유저 A] ──(TCP, Front에서 부여한 ID = 57)──▶ [Front 서버] ══(프록시 링크, HUB에서 부여한 ID = 12)══▶ [HUB 서버]
					▲                                                     ▲
				 frontSid                                              frontId
1. frontSid (유저 세션 ID)


의미: Front 서버에 접속한 실제 유저(클라이언트)의 GSClient ID입니다.


어디서 오는가:




FrontProcess.cpp에서 Front가 유저 패킷을 HUB로 릴레이할 때 헤더의 Reserve2 필드에 유저의 Client->GetId()를 담아 보냅니다.


HUB에서는 HubProcess.cpp:291에서 pBuffer->Reserve2로 꺼내며, 로그인 후 pPlayer->SetFrontSid(frontSid)로 저장합니다.




용도:




HUB가 응답을 보낼 때 Reserve2에 frontSid를 실어 보내면, Front가 HubProcess.cpp:34에서 SERVER.GetClient(Reserve2)로 해당 유저 소켓을 찾아 전달합니다.


유저가 끊어질 때 LOGOUT_CLIENT도 이 frontSid로 어떤 유저가 나갔는지 식별합니다.




2. frontId (Front 프록시 통로 ID)


의미: HUB 서버가 Accept한 Front↔HUB 간 프록시 TCP 연결(통로)의 GSClient ID입니다.


어디서 오는가:




Front는 HUB에 프록시 연결을 여러 개(예: 20개) 맺어 두고, HUB는 그 각 프록시 소켓에 자신의 GSClient ID를 부여합니다.


HUB에서는 HubProcess.cpp:290에서 패킷을 수신한 프록시 소켓의 Client->GetId()로 얻으며, 로그인 후 pPlayer->SetFront(frontId) / SetPair(frontId)로 저장합니다.




용도:




HUB가 특정 유저에게 패킷을 보낼 때 어느 Front 프록시 소켓으로 전송할지(SERVER.GetClient(frontId)) 결정합니다.


프록시 소켓 자체가 끊어졌을 때 GSHub::Disconnect → DelPlayerByFrontId(frontId)로 그 통로에 묶여 있던 유저와 대기 중 로그인을 한꺼번에 정리할 때 사용합니다.




한 줄 요약


frontSid = Front에 붙은 유저 개인 번호 (수신자 식별)


frontId = HUB에 붙은 Front 프록시 연결 번호 (전송 통로 식별)*/
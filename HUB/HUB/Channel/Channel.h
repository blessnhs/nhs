#pragma once

#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "../Player/Player.h"
#include "../Room/RoomContainer.h"

/**
 * @brief 게임(앱) 하나를 나타내는 채널입니다. 방 목록을 소유하고, 유저 조회를 이 채널 안으로 제한합니다.
 *
 * 유저의 실제 등록(세션 → Player)은 PLAYERMGR 가 맡고, 채널은 그 안의 채널별 색인을 조회합니다.
 */
class Channel
{
public:
	/**
	 * @param publicUsers true 면 채널의 모든 유저가 유저 목록 / 검색에 나오고,
	 *                    false 면 같은 계정의 기기만 나옵니다 (CCA 처럼 유저끼리 서로 몰라야 하는 앱).
	 */
	Channel(DWORD id, const char* name, bool publicUsers) : m_Id(id), m_Name(name), m_PublicUsers(publicUsers) {}

	Channel(const Channel&) = delete;
	Channel& operator=(const Channel&) = delete;

	DWORD GetId() const { return m_Id; }
	const std::string& GetName() const { return m_Name; }

	PlayerPtr FindPlayer(INT64 playerId) const;
	PlayerPtr FindPlayerByMachineId(const std::string& machineId) const;
	int PlayerCount() const;

	/** @brief viewer 가 볼 수 있는 이 채널의 유저를 ID 순으로 반환합니다. keyword 가 있으면 이름에 포함된 유저만. */
	std::vector<PlayerPtr> VisiblePlayers(const PlayerPtr& viewer, const std::string& keyword = {}) const;

	RoomContainer<GSCreator> Rooms;

private:
	const DWORD m_Id;
	const std::string m_Name;
	const bool m_PublicUsers;
};

/**
 * @brief 전체 채널과, 로그인 전 접속이 고른 채널을 관리합니다. 채널 표는 생성 후 바뀌지 않아 락 없이 읽습니다.
 */
class ChannelContainer
{
public:
	ChannelContainer();

	/** @brief 채널을 찾습니다. 없는 번호면 nullptr. */
	Channel* Search(DWORD channelId) const;

	/** @brief 로그인한 플레이어의 채널. 로그인 때 유효한 채널만 설정하므로 항상 존재합니다. */
	Channel& Of(const PlayerPtr& player) const;

	/** @brief CHANNEL_ENTER_REQ 로 고른 채널을 접속(frontId, frontSid)별로 기억합니다. */
	void SelectSession(DWORD frontId, DWORD frontSid, DWORD channelId);

	/** @brief 접속이 고른 채널. 고르지 않았으면(구버전 앱) Hub.ini 의 DEFAULT_CHANNEL. 없는 채널이면 nullptr. */
	Channel* SessionChannel(DWORD frontId, DWORD frontSid);

	void EraseSession(DWORD frontId, DWORD frontSid);
	void EraseFront(DWORD frontId);

	/** @brief DB 에 저장된 방과 최근 메시지를 각 채널로 복원합니다 (DB 워커에서 비동기 실행). */
	void LoadDBRooms();

	const std::vector<std::unique_ptr<Channel>>& All() const { return m_Channels; }

private:
	std::vector<std::unique_ptr<Channel>> m_Channels;

	std::mutex m_SessionLock;
	std::unordered_map<DWORD, std::unordered_map<DWORD, DWORD>> m_SessionChannel;	// frontId → frontSid → 채널
};

extern ChannelContainer& GetChannelContainer();

#define CHANNELMGR GetChannelContainer()

// 플레이어가 속한 채널의 방 목록
#define ROOMS_OF(PLAYER_)	CHANNELMGR.Of(PLAYER_).Rooms

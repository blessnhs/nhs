#pragma once

#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "SRWLock.h"
#pragma warning(push)
#pragma warning(disable: 4251 4244 4267)
#pragma region OMOK_FEATURE
#include "Enum.pb.h"
#pragma endregion OMOK_FEATURE
#include "Structure.pb.h"
#pragma warning(pop)

using namespace std;
typedef GSNetwork::GSObject::GSObject GSObject;

/**
 * @brief 방의 기본 속성(이름, 비밀번호, 최대 인원, 게임 타입)을 보관하는 구조체입니다.
 */
struct RoomStock
{
	string Name;
	string Passwd;
	WORD  MAX_PLAYER;
	WORD  GameType;

};

#define COLS  20         // 20
#define	ROWS  20         // 20

/**
 * @brief 방 참여 플레이어 목록과 최근 채팅 메시지 캐시를 스레드 안전하게 관리하고 방 단위 패킷 전송을 수행하는 클래스입니다.
 */
class Room : public GSObject 
{
public:
	/**
	 * @brief 메시지 목록 보호용 임계 영역을 초기화하며 Room 객체를 생성합니다.
	 */
	Room(void);

	/**
	 * @brief 캐시된 메시지 목록을 비우고 임계 영역을 해제하며 Room 객체를 소멸합니다.
	 */
	~Room(void);

	RoomStock	m_Stock;

	/**
	 * @brief 방의 플레이어 맵에 플레이어를 추가하고 플레이어의 참여 방 목록에 현재 방 ID를 등록합니다.
	 *
	 * @param Player 방에 입장시킬 플레이어 스마트 포인터.
	 * @return 등록 완료 후 항상 true를 반환합니다.
	 */
	bool InsertPlayer(PLAYER_PTR Player);

	/**
	 * @brief 새로 입장한 플레이어의 정보를 방 내 모든 플레이어에게 NEW_USER_IN_ROOM_NTY로 브로드캐스트합니다.
	 *
	 * @param Player 새로 입장한 플레이어 스마트 포인터.
	 * @param RoomNumber 알림 패킷에 포함할 방 번호.
	 */
	void SendNewUserInfo(PLAYER_PTR Player, int RoomNumber);

	/**
	 * @brief 지정한 플레이어가 현재 방에 참여 중인지 확인합니다.
	 *
	 * @param Player 존재 여부를 확인할 플레이어 스마트 포인터.
	 * @return 방에 참여 중이면 true, NULL이거나 존재하지 않으면 false를 반환합니다.
	 */
	bool FindPlayer(PLAYER_PTR Player);

	/**
	 * @brief 내부 플레이어 맵 순회 순서 기준으로 지정한 플레이어의 0 기반 위치를 반환합니다.
	 *
	 * @param Player 위치를 찾을 플레이어 스마트 포인터.
	 * @return 플레이어의 0 기반 순번. Player가 NULL이거나 방에 없으면 0을 반환합니다.
	 */
	int  FindPlayerPos(PLAYER_PTR Player);

	/**
	 * @brief 방의 플레이어 맵에서 플레이어를 제거하고 플레이어의 참여 방 목록에서도 현재 방 ID를 삭제합니다.
	 *
	 * @param Player 방에서 퇴장시킬 플레이어 스마트 포인터.
	 * @return 현재 구현에서는 제거 처리 후 항상 FALSE를 반환합니다.
	 */
	bool RemovePlayer(PLAYER_PTR Player);

    bool SetCallParticipation(PLAYER_PTR player, bool join, std::vector<PLAYER_PTR>& existingPeers);
    std::vector<PLAYER_PTR> CallRecipients(PLAYER_PTR sender);
    void PublishCallState(PLAYER_PTR extra = nullptr);

	/**
	 * @brief 현재 방에 참여 중인 플레이어 인원 수를 반환합니다.
	 *
	 * @return 현재 방 참여자 수.
	 */
	WORD GetCurrPlayer();

	/**
	 * @brief 읽기 락(ReadLockGuard) 하에 현재 방 플레이어 포인터 스냅샷 벡터를 복사하여 반환합니다.
	 *
	 * @return 유효한 플레이어 스마트 포인터 스냅샷 벡터.
	 * @note 락 보유 시간을 최소화하기 위해 복사 직후 락을 해제합니다.
	 */
	// ReadLockGuard 안에서 플레이어 포인터 스냅샷을 복사한 뒤 락을 해제한다.
	std::vector<PLAYER_PTR> GetPlayerSnapshot()
	{
		std::vector<PLAYER_PTR> players;
		ReadLockGuard lock(m_PlayerMapLock);
		players.reserve(m_PlayerMap.size());
		for (const auto& kv : m_PlayerMap)
		{
			if (kv.second != NULL)
				players.push_back(kv.second);
		}
		return players;
	}

	/**
	 * @brief 방에 참여 중인 모든 플레이어에게 Protobuf 메시지를 브로드캐스트합니다.
	 *
	 * @param snd 직렬화하여 전송할 Protobuf 메시지 참조.
	 */
	template<class T>
	void SendToAll(T& snd)
	{
		SendToAllImpl(snd, false, 0);
	}

	/**
	 * @brief 지정한 플레이어 ID를 제외한 방 내 모든 플레이어에게 Protobuf 메시지를 브로드캐스트합니다.
	 *
	 * @param snd 직렬화하여 전송할 Protobuf 메시지 참조.
	 * @param PlayerId 전송 대상에서 제외할 플레이어 고유 ID.
	 */
	template<class T>
	void SendToAll(T& snd,int PlayerId)
	{
		SendToAllImpl(snd, true, PlayerId);
	}

	/**
	 * @brief 플레이어 스냅샷을 기반으로 Protobuf 메시지를 한 번 직렬화하여 방 내 대상 세션들에 전송합니다.
	 *
	 * @param snd 직렬화하여 전송할 Protobuf 메시지 참조.
	 * @param SkipPlayer 특정 플레이어를 제외할지 여부.
	 * @param PlayerId SkipPlayer가 true일 때 제외할 플레이어 고유 ID.
	 */
	template<class T>
	void SendToAllImpl(T& snd, bool SkipPlayer, int PlayerId)
	{
		std::vector<PLAYER_PTR> players = GetPlayerSnapshot();
		if (players.empty())
			return;

		size_t BufSize = snd.ByteSizeLong();
		std::vector<BYTE> Buffer(BufSize + 1);		// +1: 크기 0인 메시지도 NULL이 아닌 포인터를 넘기기 위함
		snd.SerializeToArray(&Buffer[0], (int)BufSize);

		for (const auto& pPlayer : players)
		{
			if (SkipPlayer && pPlayer->GetId() == PlayerId)
				continue;

			GSCLIENT_PTR pSession = SERVER.GetClient(pPlayer->GetFront());

			if (pSession && pSession->GetConnected() == TRUE)
				pSession->GetTCPSocket()->WritePacket(snd.id(), 0, &Buffer[0], (DWORD)BufSize, pPlayer->GetFrontSid());
		}
	}

	/**
	 * @brief 메모리에 캐시된 방 채팅 메시지 목록을 Protobuf 반복 필드에 복사합니다.
	 *
	 * @param List 메시지를 채워 넣을 Protobuf RepeatedPtrField 포인터.
	 * @note 내부 임계 영역(m_PublicLock)으로 스레드 안전하게 동기화됩니다.
	 */
	VOID GetMessageList(google::protobuf::RepeatedPtrField<RoomMessage>* List);


	/**
	 * @brief 원시 바이트 페이로드를 방 내 모든 플레이어의 페어 세션으로 전송합니다.
	 *
	 * @param MainId 전송할 패킷 메인 프로토콜 ID.
	 * @param Data 전송할 페이로드 버퍼 포인터.
	 * @param Length 페이로드 바이트 길이.
	 */
	void SendToAll(WORD MainId, BYTE* Data, WORD Length);

	SRWLock														m_PlayerMapLock;
	std::unordered_map<DWORD, PLAYER_PTR>						m_PlayerMap;

private:
    std::unordered_set<DWORD> callParticipants;
    uint64_t callRevision = 0;

public:

	/**
	 * @brief 방 채팅 메시지를 내부 메시지 캐시 목록에 추가합니다.
	 *
	 * @param msg 추가할 채팅 메시지 객체.
	 * @note 캐시 크기가 100개를 초과하면 가장 오래된 메시지를 제거하며, m_PublicLock으로 보호됩니다.
	 */
	void AddRoomMessage(RoomMessage msg);

#pragma region OMOK_FEATURE
	enum class OmokMoveResult
	{
		Placed,
		Won,
		NotPlaying,
		NotYourTurn,
		InvalidCell
	};

	OmokMoveResult TryPlaceStone(DWORD playerId, int x, int y, eTeam team);
	void ClearBoard();
	void UpdateBoard(int x, int y, eTeam team);
	bool GetBoard(int x, int y, eTeam& _team);
	bool CheckGameResult(int _x, int _y, eTeam _stone);

	void SetState(State state);
	State GetState();

	void SetOmokGameRoom(bool isOmok) { m_IsOmokGameRoom = isOmok; }
	bool IsOmokGameRoom() const { return m_IsOmokGameRoom; }

	static constexpr int BADUK_SIZE = 19;
	enum class BadukMoveResult
	{
		Placed,
		Passed,
		BothPassed,
		NotPlaying,
		NotYourTurn,
		InvalidCell,
		Suicide,
		KoViolation
	};

	void SetBadukGameRoom(bool isBaduk) { m_IsBadukGameRoom = isBaduk; }
	bool IsBadukGameRoom() const { return m_IsBadukGameRoom; }

	// 매칭으로 만든 게임 방. 메모리에만 있고 번호도 DB 방 번호와 별개이므로 이 방 번호로 DB(ROOMS, ROOM_MSG)를 건드리면 안 된다.
	bool IsMatchRoom() const { return m_IsOmokGameRoom || m_IsBadukGameRoom; }
	void ClearBadukBoard();
	BadukMoveResult TryPlaceBadukStone(DWORD playerId, int x, int y, eTeam team, bool isPass,
		std::vector<int>& outCapturedPos, int& outBlackCaptures, int& outWhiteCaptures);
	void ComputeBadukScore(float& outBlackScore, float& outWhiteScore, std::vector<int>& deadPositions);
	bool CopyBadukForSpectator(std::string& board, bool& ended, int& blackCaptures, int& whiteCaptures);

	PLAYER_PTR GetOtherPlayer(DWORD INDEX);
	eTeam GetTeamPlayer(DWORD INDEX);
	void RecoardResult(PLAYER_PTR Winner, PLAYER_PTR Loser);

	void SET_X_Y_COLOR(byte X, byte Y, byte COLOR, int& FLAG);
	bool Get_X_Y_COLOR(byte& X, byte& Y, byte& Color, int FLAG);

	DWORD GetTurnPlayerId();
	void IncTurnPlayerId();
	std::string LevelConverter(int level);
#pragma endregion OMOK_FEATURE

private:


	list<RoomMessage> m_MessageList;

	// [LOCKFIX] 이전에는 선언만 하고 쓰지 않았음. 이제 m_MessageList(std::list) 보호에 사용한다.
	CRITICAL_SECTION												m_PublicLock;

#pragma region OMOK_FEATURE
	bool CheckGameResultLocked(int _x, int _y, eTeam _stone) const;

	std::vector<DWORD>												m_OmokSeats;
	bool															m_IsOmokGameRoom = false;
	bool															m_IsBadukGameRoom = false;
	State															m_State = State::Prepare;
	eTeam															m_Board[ROWS][COLS];
	eTeam															m_BadukBoard[BADUK_SIZE][BADUK_SIZE];
	int																m_BadukKoX = -1;
	int																m_BadukKoY = -1;
	int																m_BadukPassCount = 0;
	int																m_BadukBlackCaptures = 0;
	int																m_BadukWhiteCaptures = 0;
	int																m_TurnIndex = 0;
#pragma endregion OMOK_FEATURE

};

typedef boost::shared_ptr<Room> RoomPtr;



#define ROOM		Room 
#define ROOM_PTR	RoomPtr 


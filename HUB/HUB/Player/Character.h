#pragma once

#include <mutex>
#include <vector>
#include "Lock.h"

#include <common.h>
#include <set>

#define MAX_LEVEL 27
#define POINT 25

/**
 * @brief 캐릭터의 순위, 점수 및 승·패·무 전적 정보를 관리하는 클래스입니다.
 */
class Score
{
public:
	/**
	 * @brief 기본 생성자로 Score 객체를 생성합니다.
	 */
	Score()
#pragma region OMOK_FEATURE
		: m_Rank(0), m_Score(0), m_Win(0), m_Lose(0), m_Draw(0)
#pragma endregion OMOK_FEATURE
	{}

	/**
	 * @brief 순위, 점수 및 전적 값을 지정하여 Score 객체를 생성합니다.
	 *
	 * @param rank 순위 값.
	 * @param score 점수 값.
	 * @param win 승리 횟수.
	 * @param lose 패배 횟수.
	 * @param draw 무승부 횟수.
	 */
	Score(int rank, int score, int win, int lose, int draw)
	{
		m_Rank = rank;
		m_Score = score;
		m_Win = win;
		m_Lose = lose;
		m_Draw = draw;

	}

	/**
	 * @brief Score 객체를 소멸합니다.
	 */
	~Score() {}

	/**
	 * @brief 순위, 점수 및 승·패·무 전적 값을 일괄 설정합니다.
	 *
	 * @param rank 설정할 순위 값.
	 * @param score 설정할 점수 값.
	 * @param win 설정할 승리 횟수.
	 * @param lose 설정할 패배 횟수.
	 * @param draw 설정할 무승부 횟수.
	 */
	void SetScore(int rank, int score, int win, int lose, int draw)
	{
		m_Rank = rank;
		m_Score = score;
		m_Win = win;
		m_Lose = lose;
		m_Draw = draw;

	}

	/**
	 * @brief 현재 점수에 지정한 포인트를 누적 가감합니다.
	 *
	 * @param point 가산 또는 감산할 점수 변화량.
	 */
	void AddScorePoint(int point)
	{
		m_Score += point;
	}

	/**
	 * @brief 현재 점수 값을 반환합니다.
	 *
	 * @return 현재 저장된 정수 점수.
	 */
	int GetScorePoint()
	{
		return m_Score;
	}

	/**
	 * @brief 현재 점수를 지정한 값으로 덮어쓰고 설정된 점수를 반환합니다.
	 *
	 * @param point 새로 설정할 점수 값.
	 * @return 설정 후의 현재 점수 값.
	 */
	int SetScorePoint(int point)
	{
		m_Score = point;

		return m_Score;
	}

#pragma region OMOK_FEATURE
	void IncWin() { ++m_Win; }
	void IncLose() { ++m_Lose; }
	void IncDraw() { ++m_Draw; }
	int GetWin() const { return m_Win; }
	int GetLose() const { return m_Lose; }
	int GetDraw() const { return m_Draw; }
#pragma endregion OMOK_FEATURE

private:
	int m_Rank;
	int m_Score;
	int m_Win;
	int m_Lose;
	int m_Draw;
};

/**
 * @brief 게임 캐릭터의 이름, 준비·완료 상태, 팀, 참여 방, 점수 및 레벨을 관리하는 클래스입니다.
 */
class Character
{
public:
	/**
	 * @brief 완료 상태(false)와 레벨(0)을 초기화하며 Character 객체를 생성합니다.
	 */
	Character();

	/**
	 * @brief Character 객체를 소멸합니다.
	 */
	~Character();

	/**
	 * @brief 캐릭터 이름 문자열 참조를 반환합니다.
	 *
	 * @return 캐릭터 이름 참조.
	 */
	std::string& GetName();

	/**
	 * @brief 캐릭터 이름을 설정합니다.
	 *
	 * @param _Name 설정할 캐릭터 이름 문자열 참조.
	 */
	void SetName(std::string& _Name);

	/**
	 * @brief 캐릭터의 게임 준비 상태를 설정합니다.
	 *
	 * @param _ready 준비 완료 여부.
	 */
	void SetReady(bool _ready);

	/**
	 * @brief 캐릭터의 게임 준비 상태를 반환합니다.
	 *
	 * @return 준비 완료 상태이면 true, 아니면 false를 반환합니다.
	 */
	bool GetReady();

	/**
	 * @brief 캐릭터의 로딩·전체 준비 완료 여부를 설정합니다.
	 *
	 * @param _ready 전체 완료 여부.
	 */
	void SetAllComplete(bool _ready);

	/**
	 * @brief 캐릭터의 로딩·전체 준비 완료 여부를 반환합니다.
	 *
	 * @return 전체 완료 상태이면 true, 아니면 false를 반환합니다.
	 */
	bool GetAllComplete();

	/**
	 * @brief 캐릭터의 소속 팀 값을 설정합니다.
	 *
	 * @param _team 팀 구분 플래그 값.
	 */
	void SetTeam(bool _team);

	/**
	 * @brief 캐릭터의 소속 팀 값을 반환합니다.
	 *
	 * @return 팀 구분 바이트 값.
	 */
	byte GetTeam();

	/**
	 * @brief 참여 중인 방 목록에서 지정한 방 ID를 제거합니다.
	 *
	 * @param _id 제거할 방 ID.
	 * @note 내부 락(m_RoomLock)으로 스레드 안전하게 동기화됩니다.
	 */
	VOID DelRoom(DWORD _id);

	/**
	 * @brief 참여 중인 방 목록에 지정한 방 ID를 추가합니다.
	 *
	 * @param _id 추가할 방 ID.
	 * @note 내부 락(m_RoomLock)으로 스레드 안전하게 동기화됩니다.
	 */
	VOID SetRoom(DWORD _id);

	/**
	 * @brief 캐릭터가 참여 중인 방 ID 집합의 복사본을 반환합니다.
	 *
	 * @return 참여 방 ID 집합(std::set<DWORD>).
	 * @note 내부 락(m_RoomLock)으로 스레드 안전하게 복사하여 반환합니다.
	 */
	std::set<DWORD> GetRoom();

	/**
	 * @brief 캐릭터의 점수 객체 참조를 반환합니다.
	 *
	 * @return 내부 Score 객체 참조.
	 */
	Score& GetScore();

	/**
	 * @brief 캐릭터의 레벨을 설정합니다.
	 *
	 * @param _level 설정할 레벨 값.
	 */
	void SetLevel(int _level);

	/**
	 * @brief 캐릭터의 현재 레벨을 반환합니다.
	 *
	 * @return 현재 레벨의 바이트 값.
	 */
	byte GetLevel();

	/**
	 * @brief 경기 결과 포인트에 따라 점수와 레벨 승급·강등을 갱신합니다.
	 *
	 * @param point 가산(양수) 또는 감산(0 이하)할 점수 변화량.
	 * @note 양수 입력 시 최고 레벨(MAX_LEVEL)이면 무시하며 점수가 75 이상이면 레벨을 1 올리고 점수를 0으로 초기화합니다. 0 이하 입력 시 점수가 0이고 레벨이 1보다 크면 레벨을 1 감소시키며, 감산 후 점수가 음수가 되면 0으로 보정합니다.
	 */
	void UpdateScore(int point);

#pragma region OMOK_FEATURE
	static int CalcLevelFromWins(int totalWins);
	static int WinsRequiredForLevel(int level);
	void PromoteByWinCount();
#pragma endregion OMOK_FEATURE

private:

	std::string			m_Name;

	bool				m_Ready;
	bool				m_AllComplete;

	BYTE				m_Team;

	CGSLock m_RoomLock;
	std::set<DWORD>		m_RoomNumbers;
	
	Score				m_Score;

	DWORD				m_Level;
};
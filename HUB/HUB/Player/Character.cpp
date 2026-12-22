#include "StdAfx.h"
#include "./Character.h"

Character::Character()
{
	m_AllComplete = false;
#pragma region OMOK_FEATURE
	m_Ready = false;
	m_Team = 0;
#pragma endregion OMOK_FEATURE

	m_Level = 0;

}

Character::~Character() {}

std::string& Character::GetName()
{
	return m_Name;	
}

void Character::SetName(std::string& _Name)
{
	m_Name =  _Name;
}


void Character::SetAllComplete(bool _ready)
{
	m_AllComplete = _ready;
}

bool Character::GetAllComplete()
{
	return m_AllComplete;
}


void Character::SetTeam(bool _team)
{
	m_Team = _team;
}

byte Character::GetTeam()
{
	return m_Team;
}

void Character::SetReady(bool _ready)
{
	m_Ready = _ready;
}

bool Character::GetReady()
{
	return m_Ready;
}

VOID Character::DelRoom(DWORD _id)
{
	std::lock_guard<CGSLock> lock(m_RoomLock);
	m_RoomNumbers.erase(_id);
}

VOID Character::SetRoom(DWORD _id)
{
	std::lock_guard<CGSLock> lock(m_RoomLock);
	m_RoomNumbers.insert(_id);
}

std::set<DWORD> Character::GetRoom()
{
	std::lock_guard<CGSLock> lock(m_RoomLock);
	return m_RoomNumbers;
}

Score& Character::GetScore()
{
	return m_Score;
}

void Character::SetLevel(int _level)
{
	m_Level = _level;
}

byte Character::GetLevel()
{
	return m_Level;
}

#pragma region OMOK_FEATURE
int Character::WinsRequiredForLevel(int level)
{
	if (level <= 0) return 0;
	if (level > MAX_LEVEL) level = MAX_LEVEL;
	if (level <= 10) return level;
	if (level <= 18) return 10 + (level - 10) * 2;
	return 26 + (level - 18) * 3;
}

int Character::CalcLevelFromWins(int totalWins)
{
	if (totalWins <= 0) return 0;
	int lv = 0;
	for (int i = 1; i <= MAX_LEVEL; ++i)
	{
		if (totalWins >= WinsRequiredForLevel(i))
			lv = i;
		else
			break;
	}
	return lv;
}

void Character::PromoteByWinCount()
{
	const int wins = m_Score.GetWin();
	m_Level = static_cast<DWORD>(CalcLevelFromWins(wins));
	if (m_Level >= MAX_LEVEL)
	{
		m_Score.SetScorePoint(100);
		return;
	}
	const int curReq = WinsRequiredForLevel(static_cast<int>(m_Level));
	const int nextReq = WinsRequiredForLevel(static_cast<int>(m_Level) + 1);
	const int span = nextReq - curReq;
	const int pct = span > 0 ? ((wins - curReq) * 100) / span : 0;
	m_Score.SetScorePoint(pct < 0 ? 0 : (pct > 100 ? 100 : pct));
}
#pragma endregion OMOK_FEATURE

void Character::UpdateScore(int point)
{
#pragma region OMOK_FEATURE
	(void)point;
	PromoteByWinCount();
#pragma endregion OMOK_FEATURE
}
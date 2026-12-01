#pragma once
#include "CppSQLite3.h"

/**
 * @brief SQLite3 로컬 데이터베이스(./MS.sqlite)를 열어 로그 기록, 사용자 인증, 메모리 임계치 초과 시 백업 저장을 관리하는 클래스입니다.
 */
class GwSqlLiteMgr 
{
//private:
public:
	CppSQLite3DB m_db;

	/**
	 * @brief ./MS.sqlite 데이터베이스를 열고 log 및 Users 테이블이 없으면 새로 생성합니다.
	 */
	void makeNewDB();
	CRITICAL_SECTION m_dblock;
	char dbname[512];
	//BYTE dbflag;
	int memdbLen;
public:
	DWORD m_Tick;

	/**
	 * @brief 채팅 로그 문자열을 UTF-16으로 변환하여 chatlog 테이블에 현재 로컬 시각과 함께 저장합니다.
	 *
	 * @param log 기록할 채팅 로그 문자열(CP_ACP 인코딩).
	 * @note 5분 이상 경과하고 SQLite 메모리 사용량이 memdbLen 이상이면 SaveMemDB와 makeNewDB를 수행합니다.
	 */
	void writeChatLog(char* log);

	/**
	 * @brief 현재 열린 SQLite 데이터베이스를 타임스탬프 기반 파일(MS_YYYY_M_D_H_M_S.sqlite)로 백업한 뒤 기존 DB를 닫습니다.
	 *
	 * @return 백업 결과 SQLite 오류 코드(SQLITE_OK 등). 현재 DB 핸들이 NULL이면 0을 반환합니다.
	 */
	int SaveMemDB();

	/**
	 * @brief GwSqlLiteMgr 객체를 생성하고 임계치(60MB), 임계 영역, 데이터베이스 및 기준 시각을 초기화합니다.
	 */
	GwSqlLiteMgr();

	/**
	 * @brief 임계 영역을 제거하고 열려 있는 SQLite 데이터베이스를 닫습니다.
	 */
	~GwSqlLiteMgr();

	/**
	 * @brief 지정한 계정 ID와 데이터를 현재 로컬 시각과 함께 log 테이블에 삽입합니다.
	 *
	 * @param Accountid 로그를 남길 계정 ID 문자열.
	 * @param Data 기록할 데이터 문자열.
	 * @note 5분 이상 경과하고 SQLite 메모리 사용량이 memdbLen 이상이면 SaveMemDB와 makeNewDB를 수행합니다.
	 */
	void UpdateData(char *Accountid,char* Data);

	/**
	 * @brief log 테이블에서 지정한 계정 ID에 해당하는 모든 행을 조회하여 시스템 로그에 출력합니다.
	 *
	 * @param Accountid 조회할 계정 ID 문자열.
	 * @param Data 예비 데이터 포인터 인자(현재 구현에서는 사용하지 않음).
	 * @return 일치하는 레코드가 하나 이상 존재하면 true, 없으면 false.
	 */
	bool SelectData(char *Accountid,char *Data);

	/**
	 * @brief users 테이블에서 계정 ID와 비밀번호가 일치하는 사용자를 조회하여 인증 여부를 반환합니다.
	 *
	 * @param Accountid 인증할 사용자 계정 ID 문자열.
	 * @param passwd 인증할 사용자 비밀번호 문자열.
	 * @return 일치하는 사용자 레코드가 존재하면 true, 아니면 false.
	 */
	bool  Authentication(const char *Accountid,const char *passwd);

	CRITICAL_SECTION	m_Lock;

};

/**
 * @brief 전역 정적 GwSqlLiteMgr 싱글턴 인스턴스의 참조를 반환합니다.
 *
 * @return 전역 GwSqlLiteMgr 인스턴스 참조.
 */
extern GwSqlLiteMgr &GetSqlLiteMgr();
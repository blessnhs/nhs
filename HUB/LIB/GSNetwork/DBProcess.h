#pragma once

#include "GSOdbc.h"

#include <boost/pool/object_pool.hpp>
#include "DBJob/RequestPlayerAuth.h"


namespace GSNetwork	{	

/**
 * @brief 계정 DB(m_AccountDB)와 게임 DB(m_GameDB)의 ODBC 연결을 관리하고 로그인·인증·캐릭터 조회 쿼리를 실행하는 클래스입니다.
 */
class CDBProcess : public GSOBJECT
{
public:
	/**
	 * @brief CDBProcess 객체를 생성하고 계정 DB 및 게임 DB 포인터를 NULL로 초기화합니다.
	 */
	CDBProcess(void);

	/**
	 * @brief 할당된 계정 DB 및 게임 DB COdbc 인스턴스를 해제하고 객체를 소멸합니다.
	 */
	~CDBProcess(void);
		
	/**
	 * @brief 계정 DB와 게임 DB용 COdbc 인스턴스를 생성하고 지정한 DSN 및 계정 정보로 연결합니다.
	 *
	 * @param m_szDSNAcc 계정 DB의 ODBC DSN 이름.
	 * @param m_szDSNGame 게임 DB의 ODBC DSN 이름.
	 * @param m_szUID 데이터베이스 로그인 사용자 ID.
	 * @param m_szPWD 데이터베이스 로그인 비밀번호.
	 * @return 두 데이터베이스 모두 연결에 성공하면 true(TRUE), 하나라도 실패하면 false(FALSE).
	 */
	BOOL Initalize(	CHAR *m_szDSNAcc,CHAR *m_szDSNGame,CHAR *m_szUID,CHAR *m_szPWD);

	/**
	 * @brief 계정 DB의 SP_GW_GAME_LOGIN 저장 프로시저를 호출하여 사용자 게임 로그인을 검증합니다.
	 *
	 * @param Account 로그인할 사용자 계정 문자열.
	 * @param SessionKey 인증 세션 키 문자열.
	 * @param ChannelId 접속 대상 채널 ID.
	 * @return 프로시저 출력 결과값(sParmRet). 계정 DB가 닫혀 있으면 1, 바인딩·실행 실패 또는 결과가 0이면 0을 반환합니다.
	 */
	int	ProcedureUserLogin(const CHAR *Account,const CHAR *SessionKey,int ChannelId);

	/**
	 * @brief 게임 DB의 Character 테이블에서 지정한 계정의 캐릭터 정보를 조회하여 응답 객체에 채웁니다.
	 *
	 * @param Account 캐릭터 정보를 조회할 계정 문자열.
	 * @param pRes 조회된 캐릭터 이름, 계정, 인덱스를 저장할 RequestPlayerAuth 참조 객체.
	 * @return 정상 조회 시 _ERR_NONE, 게임 DB가 닫혀 있거나 쿼리 실행 실패 시 _ERR_NETWORK.
	 */
	int SelectCharacterInfo(const CHAR *Account,RequestPlayerAuth &pRes);

	/**
	 * @brief 계정 DB의 동시 접속자 테이블(GW_CONCURRENTUSER)에서 지정한 계정의 레코드를 삭제합니다.
	 *
	 * @param Account 동시 접속자 테이블에서 제거할 계정 문자열.
	 */
	void ClosePlayer(CHAR *Account);

	/**
	 * @brief 계정 DB의 동시 접속자 테이블(GW_CONCURRENTUSER)의 모든 레코드를 삭제합니다.
	 */
	void ClearConCurrentTable();

	/**
	 * @brief 계정 DB의 SP_GW_ACCOUNT_LOGIN 저장 프로시저를 호출하여 계정 인증을 수행하고 세션 키를 조회합니다.
	 *
	 * @param id 인증할 사용자 계정 ID.
	 * @param pw 사용자 비밀번호.
	 * @param out 발급된 세션 키(우측 공백 제거됨)를 복사받을 출력 버퍼.
	 * @param outsize 출력 버퍼의 크기(문자 수).
	 * @return 성공 시 _ERR_NONE, 네트워크/쿼리 오류 시 _ERR_NETWORK, 이미 로그인된 경우 _ERR_LOGINED, 미등록 또는 인증 실패 시 _ERR_NOTREGISTERED.
	 */
	WORD GetAuthenticKeyFromDB(const CHAR* id, const CHAR* pw, CHAR* out,const int outsize);	

	/**
	 * @brief 계정 DB의 SP_GW_INSERT_UUID 저장 프로시저를 호출하여 사용자의 인증 키와 IP 정보를 기록합니다.
	 *
	 * @param id 기록할 사용자 계정 ID.
	 * @param key 기록할 인증 키(UUID) 문자열.
	 * @param ip 접속 클라이언트 IP 문자열.
	 * @return 저장 프로시저 실행에 성공하면 true, 실패하면 false.
	 * @note 통신 오류(08S01) 감지 시 계정 DB 연결을 닫고 재연결을 시도합니다.
	 */
	bool RecordAuthenticKeyFromDB( CHAR* id,  CHAR* key,  CHAR* ip);

	/**
	 * @brief ODBC SQL 쿼리를 실행하고 실패 시 최대 20회 재시도 및 통신 오류 시 자동 재연결 후 재실행을 수행합니다.
	 *
	 * @param odbc 오류 진단 및 재연결에 사용할 COdbc 객체 포인터.
	 * @param hstmt 쿼리를 실행할 ODBC 문장 핸들.
	 * @param query 실행할 SQL 쿼리 문자열.
	 * @return 최종 SQLExecDirect 호출의 SQLRETURN 반환 코드.
	 */
	SQLRETURN	OdbcExecDirect(COdbc* odbc, SQLHSTMT	hstmt, SQLCHAR* query);


	COdbc*				m_AccountDB;
	COdbc*				m_GameDB;
};

}	

#define DBPROCESS		GSNetwork::CDBProcess
#define DBPROCESS_PTR	boost::shared_ptr<DBPROCESS>

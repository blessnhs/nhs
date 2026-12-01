#pragma once

#include <windows.h>
#include <odbcinst.h> 
#include <sql.h>
#include <sqlext.h>
#include <sqltypes.h>
#include <string.h>
#include <odbcss.h>
#include <tchar.h>

#pragma comment(lib, "odbc32.lib")

#define SQLOK(nResult)	(nResult == SQL_SUCCESS || nResult == SQL_SUCCESS_WITH_INFO)
const unsigned long MAX_CONNECT	= 128;

/**
 * @brief ODBC 문장 핸들(SQLHSTMT)의 할당/해제와 선택적 임계 영역 잠금을 RAII 방식으로 관리하는 클래스입니다.
 */
class CDBHandle
{
public:
	/**
	 * @brief 임계 영역에 진입한 뒤 ODBC 문장 핸들(SQLHSTMT)을 할당합니다.
	 *
	 * @param hdbc 문장 핸들을 할당할 ODBC 연결 핸들.
	 * @param pcs 동기화에 사용할 CRITICAL_SECTION 포인터.
	 */
	CDBHandle(SQLHDBC hdbc, LPCRITICAL_SECTION pcs) 
	{
		m_hstmt = NULL;
		m_pCS = pcs;
		EnterCriticalSection(m_pCS);
		SQLAllocHandle((SQLSMALLINT)SQL_HANDLE_STMT, hdbc, &m_hstmt);
	};

	/**
	 * @brief 임계 영역 잠금 없이 ODBC 문장 핸들(SQLHSTMT)만 할당합니다.
	 *
	 * @param hdbc 문장 핸들을 할당할 ODBC 연결 핸들.
	 */
	CDBHandle(SQLHDBC hdbc) 
	{
		m_hstmt = NULL;
		m_pCS = NULL;
		SQLAllocHandle((SQLSMALLINT)SQL_HANDLE_STMT, hdbc, &m_hstmt);
	};

	/**
	 * @brief 할당된 ODBC 문장 핸들을 해제하고 진입한 임계 영역이 있으면 해제합니다.
	 */
	~CDBHandle() 
	{
		if(m_hstmt){ SQLFreeHandle((SQLSMALLINT)SQL_HANDLE_STMT, m_hstmt); m_hstmt = NULL; }
		if(m_pCS){ LeaveCriticalSection(m_pCS); }
	};

	/**
	 * @brief 할당된 ODBC 문장 핸들(SQLHSTMT)을 반환합니다.
	 *
	 * @return 현재 보유 중인 SQLHSTMT 핸들. 할당 실패 시 NULL일 수 있습니다.
	 */
	inline SQLHSTMT GetHandle() { return m_hstmt; };
	/*void CloseHandle() 
	{ 
		if(m_hstmt)
		{ 
			SQLFreeHandle((SQLSMALLINT)SQL_HANDLE_STMT, m_hstmt); 
			m_hstmt = NULL; 
		}
	};*/
private:
	SQLHSTMT			m_hstmt;
	LPCRITICAL_SECTION	m_pCS;
};

/**
 * @brief ODBC 데이터베이스 연결 생성, 종료, 재연결 및 진단 오류 로깅을 관리하는 클래스입니다.
 */
class COdbc
{
public:
	/**
	 * @brief COdbc 객체를 생성하고 핸들 및 임계 영역을 초기화합니다.
	 */
	COdbc(void);

	/**
	 * @brief 임계 영역을 제거하고 열려 있는 ODBC 연결이 있으면 닫습니다.
	 */
	virtual ~COdbc(void);

public:
	SQLHDBC	m_hdbc;
	CRITICAL_SECTION m_csDBHandle;
	
	/**
	 * @brief 현재 ODBC 연결 핸들이 열려 있는지 확인합니다.
	 *
	 * @return 연결 핸들(m_hdbc)이 유효하면 true, 아니면 false.
	 */
	inline bool IsOpen ();

	/**
	 * @brief DSN 또는 SQL Server IP 기반 연결 문자열을 구성하여 ODBC 데이터베이스에 연결합니다.
	 *
	 * @param szDSN 접속할 DSN 이름 또는 서버 주소(is_ipconnect가 true인 경우).
	 * @param szUID 데이터베이스 로그인 사용자 ID.
	 * @param szPWD 데이터베이스 로그인 비밀번호.
	 * @param is_ipconnect true이면 SQL Server 드라이버 직접 접속 문자열을 사용하고, false이면 DSN 문자열을 사용합니다.
	 * @return 연결에 성공하면 true, 실패하면 false.
	 * @note 내부적으로 ODBC 3.0, 연결 풀링, 자동 커밋(ON), 로그인 타임아웃(2000)을 설정한 뒤 SQLDriverConnect를 호출합니다.
	 */
	bool Open(LPCTSTR szDSN, LPCTSTR szUID, LPCTSTR szPWD, bool is_ipconnect=false);

	/**
	 * @brief SQLConnect API를 사용하여 지정한 ODBC 데이터 원본에 연결합니다.
	 *
	 * @param odbcName 접속할 ODBC 데이터 원본(DSN) 이름.
	 * @param loginName 데이터베이스 로그인 사용자 이름.
	 * @param loginPwd 데이터베이스 로그인 비밀번호.
	 * @return 이미 열려 있거나 연결에 성공하면 true, 입력값이 비어 있거나 연결에 실패하면 false.
	 */
	bool Open2(LPCTSTR odbcName, LPCTSTR loginName, LPCTSTR loginPwd);

	/**
	 * @brief 현재 ODBC 연결을 종료하고 연결 핸들과 환경 핸들을 해제합니다.
	 */
	void Close();

	/**
	 * @brief 기존 ODBC 연결을 닫고 저장된 연결 문자열로 재연결을 시도합니다.
	 *
	 * @return 재연결에 성공하면 true, 실패하면 false.
	 * @note 재연결 결과를 시스템 로그에 기록하고 실패 여부에 따라 재연결 플래그를 갱신합니다.
	 */
	bool ReConnect();

	/**
	 * @brief 문장 핸들의 ODBC 진단 오류 정보를 조회하여 버퍼에 기록하고 시스템 로그에 출력합니다.
	 *
	 * @param hstmt 진단 정보를 조회할 ODBC 문장 핸들.
	 * @param errfunction 오류가 발생한 호출 함수 이름 문자열.
	 * @param error_str 포맷된 오류 메시지를 기록할 출력 문자열 버퍼.
	 * @return 통신 링크 장애 상태(SQLSTATE "08S01")가 감지되면 true, 아니면 false.
	 */
	bool SQLErrorMsg(SQLHSTMT hstmt, LPCSTR errfunction, char* error_str);
	//bool SQLErrorMsg(SQLHSTMT hstmt, LPCSTR errfunction, int& error);

	/**
	 * @brief 문장 핸들의 ODBC 진단 오류 정보를 조회하여 시스템 로그에 출력합니다.
	 *
	 * @param hstmt 진단 정보를 조회할 ODBC 문장 핸들.
	 * @param errfunction 오류가 발생한 호출 함수 이름 문자열.
	 * @return 통신 링크 장애 상태(SQLSTATE "08S01")가 감지되면 true, 아니면 false.
	 */
	bool SQLErrorMsg(SQLHSTMT hstmt, LPCSTR errfunction);

	/**
	 * @brief 지정한 ODBC 핸들 유형과 핸들의 진단 오류 정보를 조회하여 시스템 로그에 출력합니다.
	 *
	 * @param HandleType 조회할 ODBC 핸들의 유형(예: SQL_HANDLE_DBC, SQL_HANDLE_STMT).
	 * @param Handle 진단 정보를 조회할 ODBC 핸들.
	 * @return 문장 핸들에서 SQLSTATE "08S01" 오류가 감지되면 true, 아니면 false.
	 */
	bool SQLErrorMsg(SQLSMALLINT HandleType, SQLHANDLE Handle);

	/**
	 * @brief 현재 설정된 재연결 필요 플래그 값을 반환합니다.
	 *
	 * @return 재연결이 필요한 상태이면 true, 아니면 false.
	 */
	inline bool GetRecconectFlag(){ return m_bReconnectFlag; }

	/**
	 * @brief 재연결 필요 플래그 값을 설정합니다.
	 *
	 * @param v 설정할 재연결 플래그 값.
	 */
	inline void SetRecconectFlag(bool v){ m_bReconnectFlag=v; }
	
private:
	SQLHENV m_henv;
	SQLCHAR m_szConnect[MAX_CONNECT];
	bool m_bReconnectFlag;

	bool Open(); 
};
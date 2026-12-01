#pragma once

using namespace std;

/**
 * @brief Front 데이터베이스("Front")에 대한 MongoDB 인증·방·게시판 쿼리를 위임 처리하는 DB 프로세스 클래스입니다.
 */
class CDBProcessCer : public GSNetwork::GSObject::GSObject
{
public:
	/**
	 * @brief CDBProcessCer 인스턴스를 생성하고 "Front" 데이터베이스용 MongoDB 객체를 할당합니다.
	 */
	CDBProcessCer(void);

	/**
	 * @brief CDBProcessCer 인스턴스를 소멸하며 내부 MongoDB 객체를 해제합니다.
	 */
	~CDBProcessCer(void);
	
	/**
	 * @brief DB 프로세스 상태를 오픈(m_IsOpen = true)으로 초기화합니다.
	 *
	 * @return 항상 true(TRUE)를 반환합니다.
	 */
	BOOL Initalize();

	/**
	 * @brief 사용자 로그인을 검증하거나 신규 계정을 생성하고 동시접속자 정보를 등록합니다.
	 *
	 * @param id 사용자 Google UID 문자열.
	 * @param pwd 사용자 비밀번호 문자열.
	 * @param szKey 신규 계정 생성 시 발급되는 UUID 세션 키를 반환할 출력 참조.
	 * @param Score 기존 계정의 점수를 반환할 출력 참조.
	 * @param Index 기존 또는 신규 발급된 사용자 고유 인덱스를 반환할 출력 참조.
	 * @param Level 기존 계정의 레벨을 반환할 출력 참조.
	 * @return 성공 시 0, 비밀번호 불일치·DB 삽입 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int	 ProcedureUserLogin(const std::string id, const std::string pwd, std::string& szKey, int& Score, INT64& Index, int& Level);


	/**
	 * @brief 동시접속자 컬렉션(CONCURRENTUSER)에서 지정한 사용자의 로그아웃을 처리합니다.
	 *
	 * @param id 로그아웃할 사용자의 고유 인덱스(INDEX).
	 * @return 성공 시 0, 예외 발생 시 -1을 반환합니다.
	 */
	int	 ProcedureUserLogout(const INT64 id);

	/**
	 * @brief 동시접속자 컬렉션(CONCURRENTUSER)의 모든 레코드를 삭제합니다.
	 *
	 * @return 성공 시 0, 예외 발생 시 -1을 반환합니다.
	 */
	int  DeleteAllConcurrentUser();

	/**
	 * @brief 닉네임 중복 여부를 확인하고 사용 가능하면 해당 계정의 닉네임을 갱신합니다.
	 *
	 * @param Name 중복 검사 및 설정할 닉네임 문자열.
	 * @param Index 닉네임을 갱신할 계정의 고유 인덱스.
	 * @return 닉네임이 중복되지 않고 계정 갱신에 성공하면 true, 이미 존재하거나 실패 시 false를 반환합니다.
	 */
	bool NickNameCheck(string Name, INT64 Index);

	/**
	 * @brief 사용자 문의(QNS) 내용을 DB에 등록합니다.
	 *
	 * @param Index 문의를 작성한 사용자의 고유 인덱스.
	 * @param contents 문의 내용 문자열.
	 * @return 등록 성공 시 0, 삽입 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int UpdaetQNS(INT64 Index, string contents);

	/**
	 * @brief 공지사항 목록을 등록 시각 내림차순으로 최대 100건 조회합니다.
	 *
	 * @return (인덱스, 내용, 등록 시각) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 */
	std::list<tuple<__int64, string, string>> NoticeInfoInfo();

	/**
	 * @brief VERSION 컬렉션에서 기본 타입(1)의 서버 버전 값을 조회합니다.
	 *
	 * @return 조회된 버전의 부동소수점 값. 항목이 없거나 예외 발생 시 0을 반환합니다.
	 */
	double ProcedureVersion();


	/**
	 * @brief 기도 목록(PRAY)을 등록 시각 내림차순으로 조회합니다.
	 *
	 * @return (작성자 이름, 내용, 작성 시각 문자열) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 * @note 내부 MongoDB::PrayList 기본 제한에 따라 최대 100건을 조회합니다.
	 */
	list<tuple<string, string,string>> PrayList();

	/**
	 * @brief 새 기도 항목을 PRAY 컬렉션에 등록합니다.
	 *
	 * @param name 작성자 이름.
	 * @param contents 기도 내용 문자열.
	 * @return 등록 성공 시 0, 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int RegPray(string name, string contents);

	/**
	 * @brief 새 채팅방을 생성하고 생성자를 방 참여자 목록에 추가합니다.
	 *
	 * @param room_name 생성할 방 이름.
	 * @param user_id 방을 생성하는 사용자의 고유 인덱스.
	 * @param user_name 방을 생성하는 사용자의 이름.
	 * @return 성공 시 생성된 방의 ID(0 이상), 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int CreateRoom(string room_name, INT64 user_id, string user_name);

	/**
	 * @brief 기존 방에 사용자를 입장시켜 참여자 목록(ROOM_USERS)에 등록합니다.
	 *
	 * @param room_id 입장할 방 ID.
	 * @param user_id 입장할 사용자의 고유 인덱스.
	 * @param user_name 입장할 사용자의 이름.
	 * @return 입장 성공(또는 이미 등록된 사용자) 시 0, 방이 없거나 실패 시 -1을 반환합니다.
	 */
	int EnterRoom(int room_id, INT64 user_id, string user_name);

	/**
	 * @brief 방에서 사용자를 퇴장시키고 남은 참여자가 없으면 방 자체를 삭제합니다.
	 *
	 * @param room_id 퇴장할 방 ID.
	 * @param user_id 퇴장할 사용자의 고유 인덱스.
	 * @param user_name 퇴장할 사용자의 이름.
	 * @return 퇴장 후 다른 참여자가 남아 있으면 0, 마지막 참여자 퇴장으로 방이 삭제되면 1, 방이 없거나 예외 시 -1을 반환합니다.
	 */
	int LeaveRoom(int room_id, INT64 user_id, string user_name);

	/**
	 * @brief 지정한 방의 채팅 메시지를 ROOM_MSG 컬렉션에 저장합니다.
	 *
	 * @param room_id 메시지가 속한 방 ID.
	 * @param user_id 메시지를 보낸 사용자의 고유 인덱스.
	 * @param user_name 메시지를 보낸 사용자의 이름.
	 * @param msg 메시지 본문 문자열.
	 * @param time 메시지 작성 시각 문자열.
	 * @return 저장 성공 시 0, 삽입 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int AddRoomMessage(int room_id, INT64 user_id, string user_name, string msg,string time);

	/**
	 * @brief 방 메시지 목록(ROOM_MSG)을 시간 내림차순으로 조회합니다.
	 *
	 * @param room_id 조회 대상 방 ID.
	 * @param count 조회할 최대 메시지 수 (기본값 100).
	 * @return (사용자 ID, 이름, 방 ID, 시각, 메시지 본문) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 * @note 하위 MongoDB::LoadRoomMessage 구현은 현재 room_id 필터 없이 전체 ROOM_MSG에서 최근 count건을 조회합니다.
	 */
	std::list<tuple<__int64, string, int, string, string>> LoadRoomMessage(int room_id, int count = 100);

	/**
	 * @brief ROOMS 컬렉션에 등록된 방 목록을 조회합니다.
	 *
	 * @param count 조회 요청 개수 (기본값 100).
	 * @return (방 ID, 방 이름, 비밀번호) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 * @note 하위 MongoDB::LoadRooms 구현은 현재 count 제한을 적용하지 않고 전체 문서를 반환합니다.
	 */
	std::list<tuple<int, string, string>> LoadRooms(int count = 100);

	bool				m_IsOpen;

	// [LOCKFIX] »ç¿ëÇÏÁö ¾Ê´ø CRITICAL_SECTION m_CS Á¦°Å

	MongoDB				*m_DB;

};

#define DBPROCESS_CER CDBProcessCer
#define DBPROCESS_CER_PTR boost::shared_ptr<DBPROCESS_CER>

/**
 * @brief 프로세스 전역 CDBProcessCer 싱글톤 인스턴스를 반환합니다.
 *
 * @return 정적 CDBProcessCer 객체에 대한 참조.
 */
extern CDBProcessCer &GetDBProcess();


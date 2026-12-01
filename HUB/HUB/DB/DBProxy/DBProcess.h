#pragma once

using namespace std;

/**
 * @brief 내부 MongoDB 객체를 래핑하여 계정, 방, 채팅, 카메라, 구매 및 콘텐츠 DB 연산을 위임하는 프록시 클래스입니다.
 */
class CDBProcessCer : public GSNetwork::GSObject::GSObject
{
public:
	/**
	 * @brief 기본 데이터베이스("CCA")용 MongoDB 인스턴스를 동적 할당하며 CDBProcessCer를 생성합니다.
	 */
	CDBProcessCer(void);

	/**
	 * @brief 내부에 할당된 MongoDB 인스턴스를 해제하며 CDBProcessCer를 소멸합니다.
	 */
	~CDBProcessCer(void);
	
	/**
	 * @brief DB 프로세스 객체를 사용 가능 상태(m_IsOpen = true)로 초기화합니다.
	 *
	 * @return 초기화 완료 후 항상 true를 반환합니다.
	 */
	BOOL Initalize();

	/**
	 * @brief MongoDB에 위임하여 사용자 로그인 및 신규 계정 생성을 처리합니다.
	 *
	 * @param id 사용자 Google UID 문자열.
	 * @param pwd 비밀번호 문자열.
	 * @param szKey 신규 계정 생성 시 발급되는 세션 키가 저장되는 출력 참조.
	 * @param Score 기존 계정의 점수가 저장되는 출력 참조.
	 * @param Index 계정 고유 인덱스가 저장되는 출력 참조.
	 * @param Level 기존 계정의 레벨이 저장되는 출력 참조.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int	 ProcedureUserLogin(const std::string id, const std::string pwd, std::string& szKey, int& Score, INT64& Index, int& Level);


	/**
	 * @brief MongoDB에서 지정한 사용자의 동시접속 기록을 삭제합니다.
	 *
	 * @param id 로그아웃할 사용자의 계정 고유 인덱스.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int	 ProcedureUserLogout(const INT64 id);

	/**
	 * @brief MongoDB의 모든 동시접속자 기록을 삭제합니다.
	 *
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int  DeleteAllConcurrentUser();

	/**
	 * @brief 닉네임 중복 여부를 확인하고 사용 가능하면 해당 계정의 닉네임을 갱신합니다.
	 *
	 * @param Name 검사 및 설정할 닉네임 문자열.
	 * @param Index 대상 계정의 고유 인덱스.
	 * @return 닉네임 갱신에 성공하면 true, 중복이거나 실패하면 false를 반환합니다.
	 */
	bool NickNameCheck(string Name, INT64 Index);

	/**
	 * @brief 사용자의 문의(QnA) 내용을 DB에 등록합니다.
	 *
	 * @param Index 작성자 계정 고유 인덱스.
	 * @param contents 문의 내용 문자열.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int UpdaetQNS(INT64 Index, string contents);

	/**
	 * @brief DB에서 최신순 공지사항 목록을 조회합니다.
	 *
	 * @return (공지 인덱스, 공지 내용, 등록 시각) 튜플 목록.
	 */
	std::list<tuple<__int64, string, string>> NoticeInfoInfo();

	/**
	 * @brief DB에서 타입 1에 해당하는 서버 버전 값을 조회합니다.
	 *
	 * @return 조회된 버전 값. 실패 시 0.0f를 반환합니다.
	 */
	float ProcedureVersion();


	/**
	 * @brief DB에서 최신순 기도문 목록을 조회합니다.
	 *
	 * @return (작성자 이름, 기도문 내용, 작성 시각 문자열) 튜플 목록.
	 */
	list<tuple<string, string,string>> PrayList();

	/**
	 * @brief 새 기도문을 DB에 등록합니다.
	 *
	 * @param name 작성자 이름.
	 * @param contents 기도문 내용.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int RegPray(string name, string contents);

	/**
	 * @brief DB에 새 방을 생성하고 생성자를 방 멤버로 등록합니다.
	 *
	 * @param room_name 생성할 방 이름.
	 * @param user_id 생성자 사용자 ID.
	 * @param user_name 생성자 사용자 이름.
	 * @return 생성된 방 ID. 실패 시 -1을 반환합니다.
	 */
	int CreateRoom(string room_name, INT64 user_id, string user_name);

	/**
	 * @brief DB에 사용자의 방 입장 정보를 기록합니다.
	 *
	 * @param room_id 입장할 방 ID.
	 * @param user_id 입장하는 사용자 ID.
	 * @param user_name 입장하는 사용자 이름.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int EnterRoom(int room_id, INT64 user_id, string user_name);

	/**
	 * @brief DB에서 사용자의 방 퇴장 정보를 처리합니다.
	 *
	 * @param room_id 퇴장할 방 ID.
	 * @param user_id 퇴장하는 사용자 ID.
	 * @param user_name 퇴장하는 사용자 이름.
	 * @return 방 유지 시 0, 마지막 사용자가 나가 방까지 삭제되면 1, 실패 시 -1을 반환합니다.
	 */
	int LeaveRoom(int room_id, INT64 user_id, string user_name);

	/**
	 * @brief DB에 방 채팅 메시지를 저장합니다.
	 *
	 * @param room_id 방 ID.
	 * @param user_id 작성자 사용자 ID.
	 * @param user_name 작성자 사용자 이름.
	 * @param msg 채팅 메시지 본문.
	 * @param time 작성 시각 문자열.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int AddRoomMessage(int room_id, INT64 user_id, string user_name, string msg,string time);

	/**
	 * @brief DB에서 최근 방 채팅 메시지 목록을 조회합니다.
	 *
	 * @param room_id 조회 대상 방 ID.
	 * @param count 조회할 최대 메시지 개수 (기본값: 100).
	 * @return (사용자 ID, 작성자 이름, 방 ID, 시각 문자열, 메시지 본문) 튜플 목록.
	 */
	std::list<tuple<__int64, string, int, string, string>> LoadRoomMessage(int room_id, int count = 100);

	/**
	 * @brief DB에 저장된 방 목록을 조회합니다.
	 *
	 * @param count 조회할 최대 방 개수 (기본값: 100).
	 * @return (방 ID, 방 이름, 비밀번호) 튜플 목록.
	 */
	std::list<tuple<int, string, string>> LoadRooms(int count = 100);

	/**
	 * @brief DB에 사용자의 카메라 기기를 등록합니다.
	 *
	 * @param INDEX 소유자 계정 고유 인덱스.
	 * @param machine_id 카메라 기기 고유 ID.
	 * @param machine_name 카메라 기기 이름.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int RegisterCamera(int64_t INDEX, std::string machine_id, std::string machine_name);

	/**
	 * @brief DB에서 사용자의 카메라 기기를 삭제합니다.
	 *
	 * @param INDEX 소유자 계정 고유 인덱스.
	 * @param machine_id 삭제할 카메라 기기 고유 ID.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int DeleteCamera(int64_t INDEX, std::string machine_id);

	/**
	 * @brief DB에 사용자의 구매 내역을 저장합니다.
	 *
	 * @param INDEX 구매자 계정 고유 인덱스.
	 * @param purchase_id 구매 식별자 문자열.
	 * @return 성공 시 0, 실패 시 -1을 반환합니다.
	 */
	int InsertPurchase(int64_t INDEX, std::string purchase_id);

	/**
	 * @brief DB에서 사용자의 구매 ID 목록을 조회합니다.
	 *
	 * @param INDEX 조회할 계정 고유 인덱스.
	 * @return 구매 ID 문자열 목록.
	 */
	std::list<string> GetPurchaseList(int64_t INDEX);



	/**
	 * @brief DB에서 사용자의 등록 카메라 목록을 조회합니다.
	 *
	 * @param INDEX 조회할 소유자 계정 고유 인덱스.
	 * @param count 조회할 최대 카메라 개수 (기본값: 5).
	 * @return (계정 인덱스, 기기 ID, 기기 이름) 튜플 목록.
	 */
	std::list<tuple<INT64, string, string>> RegCameraList(int64_t INDEX, int count = 5);


	bool				m_IsOpen;

	// [LOCKFIX] »ç¿ëÇÏÁö ¾Ê´ø CRITICAL_SECTION m_CS Á¦°Å

	MongoDB				*m_DB;

};

#define DBPROCESS_CER CDBProcessCer
#define DBPROCESS_CER_PTR boost::shared_ptr<DBPROCESS_CER>

/**
 * @brief 전역 CDBProcessCer 싱글톤 인스턴스 참조를 반환합니다.
 *
 * @return CDBProcessCer 전역 인스턴스 참조.
 */
extern CDBProcessCer &GetDBProcess();


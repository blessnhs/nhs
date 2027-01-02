#pragma once

#include <list>
#include <map>
#include <string>
#include <tuple>
#include <vector>

using namespace std;

struct RoomChatRecord
{
	std::string name, time, text, videoId;
	std::vector<std::string> photos;
};

/**
 * @brief MongoDB 커넥션 풀을 통해 계정, 동시접속, 방, 채팅, 카메라, 구매 및 콘텐츠 데이터를 처리하는 클래스입니다.
 */
class MongoDB
{
public:
	/**
	 * @brief 지정한 기본 데이터베이스 이름으로 MongoDB 객체를 생성합니다.
	 *
	 * @param db_name 사용할 기본 데이터베이스 이름 (기본값: "CCA").
	 */
	MongoDB(const std::string& db_name = "CCA")
	{
		default_db_name = db_name;
	}

	/**
	 * @brief MongoDB 객체의 가상 소멸자입니다.
	 */
	virtual ~MongoDB() {}

	/**
	 * @brief 내부 MongoDB 커넥션 풀이 사용할 연결 URI를 설정합니다.
	 *
	 * @param uri MongoDB 연결 URI 문자열.
	 * @note 빈 문자열이거나 커넥션 풀이 이미 초기화된 이후에 호출하면 무시됩니다.
	 */
	static void ConfigurePool(const std::string& uri);

	/**
	 * @brief 쿼리 실행 시 사용할 기본 데이터베이스 이름을 설정합니다.
	 *
	 * @param db_name 새로 적용할 데이터베이스 이름.
	 */
	void SetDatabaseName(const std::string& db_name)
	{
		default_db_name = db_name;
	}

	/**
	 * @brief 현재 설정된 기본 데이터베이스 이름을 반환합니다.
	 *
	 * @return 기본 데이터베이스 이름에 대한 상수 참조.
	 */
	const std::string& GetDatabaseName() const
	{
		return default_db_name;
	}

private:

	std::string default_db_name = "Antioch";

public:

	/**
	 * @brief 컬렉션 인덱스를 생성하기 위한 진입점입니다.
	 *
	 * @note 현재 구현은 비어 있으며 인덱스 생성은 DB 측에서 직접 관리합니다.
	 */
	void CreateIndex();

	/**
	 * @brief VERSION 컬렉션에서 지정한 타입의 버전 값을 조회합니다.
	 *
	 * @param type 조회할 버전 타입 코드.
	 * @return 조회된 버전의 실수 값. 문서가 없거나 예외가 발생하면 0을 반환합니다.
	 */
	double ProcedureVersion(int type);

	/**
	 * @brief 닉네임 중복 여부를 확인하고 사용 가능하면 해당 계정의 닉네임을 갱신합니다.
	 *
	 * @param name 검사 및 설정할 닉네임 문자열.
	 * @param Index 대상 계정의 고유 인덱스(INDEX).
	 * @return 닉네임이 중복되지 않아 갱신에 성공하면 true, 이미 존재하거나 실패·예외 시 false를 반환합니다.
	 */
	bool IsExistNickName(const std::string& name, int64_t Index);

	/**
	 * @brief NOTICE 컬렉션에서 최신순으로 최대 100건의 공지사항 목록을 조회합니다.
	 *
	 * @return (공지 인덱스, 공지 내용, 등록 시각) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 */
	std::list<tuple<INT64, string, string>> NoticeInfoInfo();

	/**
	 * @brief QNS 컬렉션에 사용자의 문의(QnA) 내용을 등록합니다.
	 *
	 * @param Index 작성자 계정의 고유 인덱스.
	 * @param contents 등록할 문의 내용 문자열.
	 * @return 삽입 성공 시 0, 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int UpdaetQNS(int64_t Index, const std::string& contents);

	/**
	 * @brief CAMERA 컬렉션에 사용자의 카메라 기기를 등록합니다.
	 *
	 * @param INDEX 소유자 계정의 고유 인덱스.
	 * @param machine_id 등록할 카메라 기기의 고유 식별자.
	 * @param machine_name 표시용 카메라 기기 이름.
	 * @param max_cameras 계정당 허용 최대 카메라 수 (0 이하이면 제한 없음).
	 * @return 등록 성공 또는 이미 등록된 기기인 경우 0, 최대 등록 수 초과 시 2, 삽입 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int RegisterCamera(int64_t INDEX, const std::string& machine_id, const std::string& machine_name, int max_cameras = 0);

	/**
	 * @brief CAMERA 컬렉션에서 지정한 사용자와 기기 ID에 일치하는 카메라 정보를 삭제합니다.
	 *
	 * @param INDEX 소유자 계정의 고유 인덱스.
	 * @param machine_id 삭제할 카메라 기기의 고유 식별자.
	 * @return 삭제 성공 시 0, 예외 발생 시 -1을 반환합니다.
	 */
	int DeleteCamera(int64_t INDEX, const std::string& machine_id);

	/**
	 * @brief CAMERA 컬렉션에서 등록된 카메라의 표시 이름을 변경합니다.
	 * @return 성공 시 0, 해당 카메라 없음 시 1, 예외 시 -1.
	 */
	int RenameCamera(int64_t INDEX, const std::string& machine_id, const std::string& new_name);

	struct CameraShareRecord
	{
		int64_t ownerIndex = -1;
		std::string ownerEmail;
		std::string machineId;
		std::string machineName;
		std::string guestEmail;
		bool canControl = false;
		int64_t createdAtMs = 0;
	};

	/**
	 * @brief 가족 공유 추가/권한 갱신 (CAMERA_SHARES). 최대 10명까지 공유 허용.
	 * @return 0=성공, 1=카메라 소유 아님, 2=공유 인원 초과, -1=오류.
	 */
	int ShareCamera(int64_t ownerIndex, const std::string& ownerEmail, const std::string& machineId, const std::string& guestEmail, bool canControl);

	/**
	 * @brief 가족 공유 해제 (guestEmail 지정 시 소유자 해제, 빈 문자열이면 게스트 본인 탈퇴).
	 */
	int UnshareCamera(int64_t requesterIndex, const std::string& requesterEmail, const std::string& machineId, const std::string& guestEmail);

	/**
	 * @brief 소유자가 특정 카메라에 공유한 구성원 목록을 조회합니다.
	 */
	std::vector<CameraShareRecord> GetCameraShares(int64_t ownerIndex, const std::string& machineId);

	/**
	 * @brief 지정한 이메일로 공유받은 카메라 목록을 조회합니다.
	 */
	std::vector<CameraShareRecord> GetSharedCamerasForGuest(const std::string& guestEmail);

	/**
	 * @brief 시청자가 카메라에 접근 가능한지(소유자 또는 가족 공유) 및 제어 권한 여부를 확인합니다.
	 */
	bool CheckCameraAccess(int64_t viewerIndex, const std::string& viewerEmail, int64_t cameraOwnerIndex, const std::string& machineId, bool& outCanControl);

	/**
	 * @brief 특정 카메라를 공유받은 게스트 이메일 목록을 조회합니다 (감지 알림 전달용).
	 */
	std::vector<std::string> GetSharedGuestEmails(int64_t ownerIndex, const std::string& machineId);


	struct SubscriptionRecord
	{
		int64_t index = -1;
		std::string packageName;
		std::string productId;
		std::string purchaseToken;
		std::string orderId;
		std::string subscriptionState;
		int64_t expiryTimeMs = 0;
		bool autoRenewing = false;
		bool acknowledged = false;
		int64_t updatedAtMs = 0;
	};

	/**
	 * @brief SUBSCRIPTIONS 컬렉션에 Google Play 구독 검증 결과를 저장/갱신합니다.
	 *        동일한 purchaseToken 이 다른 계정에 이미 등록되어 있으면 -2를 반환해 영수증 도용을 차단합니다.
	 */
	int UpsertSubscription(const SubscriptionRecord& rec);

	/**
	 * @brief purchaseToken 기준으로 구독 상태(갱신/취소/환불/만료)를 갱신하고 소유 계정 INDEX 를 반환합니다.
	 * @return 성공 시 0, 해당 토큰이 DB에 없으면 1, 오류 시 -1.
	 */
	int UpdateSubscriptionByToken(
		const std::string& purchaseToken,
		const std::string& subscriptionState,
		int64_t expiryTimeMs,
		bool autoRenewing,
		bool acknowledged,
		const std::string& orderId,
		int64_t& outIndex);

	/**
	 * @brief 지정한 계정의 모든 구독 레코드(재검증/만료 점검용)를 조회합니다.
	 */
	std::vector<SubscriptionRecord> GetSubscriptionsForUser(int64_t index);

	/**
	 * @brief PURCHASE 컬렉션에 사용자의 구매 내역을 저장합니다.
	 *
	 * @param INDEX 구매자 계정의 고유 인덱스.
	 * @param purchase_id 저장할 구매(상품) 식별자.
	 * @return 저장 성공 또는 이미 동일한 구매 내역이 존재하는 경우 0, 삽입 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int InsertPurchase(int64_t INDEX, const std::string& purchase_id);

	/**
	 * @brief 현재 유효한 구독(SUBSCRIPTIONS, 만료 전 활성 상태) 및 구매 ID 목록을 조회합니다.
	 *
	 * @param INDEX 조회할 계정의 고유 인덱스.
	 * @return 유효한 상품 ID 목록. 예외 발생 시 빈 목록을 반환합니다.
	 */
	std::list<string> GetPurchaseList(int64_t INDEX);

	struct ViewingQuota
	{
		int remainingSeconds = 0;
		int bonusSeconds = 0;
		bool rewardGranted = false;
	};
	bool UpdateViewingQuota(int64_t index, int seconds, const std::string& rewardId, ViewingQuota& result);

	/**
	 * @brief CAMERA 컬렉션에서 지정한 사용자의 등록 카메라 목록을 최신순으로 조회합니다.
	 *
	 * @param INDEX 조회할 소유자 계정의 고유 인덱스.
	 * @param count 조회할 최대 카메라 개수 (기본값: 5).
	 * @return (계정 인덱스, 기기 ID, 기기 이름) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 */
	std::list<tuple<INT64, string, string>> RegCameraList(int64_t INDEX, int count = 5);

	/**
	 * @brief PRAY 컬렉션에서 기도문 목록을 최신순으로 조회합니다.
	 *
	 * @param count 조회할 최대 기도문 개수 (기본값: 100).
	 * @return (작성자 이름, 기도문 내용, 작성 시각 문자열) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 */
	std::list<tuple<string, string, string>> PrayList(int count = 100);

	/**
	 * @brief PRAY 컬렉션에 현재 로컬 시각과 함께 새 기도문을 등록합니다.
	 *
	 * @param name 작성자 이름.
	 * @param contents 기도문 내용.
	 * @return 삽입 성공 시 0, 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int UpdaetPray(const std::string& name, const std::string& contents);

	/**
	 * @brief CONCURRENTUSER 컬렉션에서 지정한 사용자의 동시접속 기록을 모두 삭제합니다.
	 *
	 * @param id 로그아웃할 사용자의 계정 고유 인덱스.
	 * @return 삭제 성공 시 0, 예외 발생 시 -1을 반환합니다.
	 */
	int	 ProcedureUserLogout(const int64_t id);

	/**
	 * @brief CONCURRENTUSER 컬렉션의 모든 동시접속 기록을 삭제합니다.
	 *
	 * @return 삭제 성공 시 0, 예외 발생 시 -1을 반환합니다.
	 * @note 주로 서버 기동 시 이전 비정상 종료로 남은 동시접속 데이터를 정리할 때 호출합니다.
	 */
	int  DeleteAllConcurrentUser();

	/**
	 * @brief INDEX 컬렉션의 시퀀스 카운터를 원자적으로 1 증가시켜 다음 고유 인덱스를 발급합니다.
	 *
	 * @return 발급된 64비트 정수 인덱스. 시퀀스 조회·초기화 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int64_t GetNextIndex();

	/**
	 * @brief Google UID로 사용자 계정을 조회하거나 신규 생성하여 로그인 절차를 처리합니다.
	 *
	 * @param google_uid Google OAuth 고유 사용자 식별자(sub).
	 * @param pwd 비밀번호 문자열.
	 * @param szKey 신규 계정 생성 시 발급되는 UUID 세션 키가 저장되는 출력 참조.
	 * @param Score 기존 계정의 점수가 저장되는 출력 참조.
	 * @param Index 기존 또는 신규 생성된 계정의 고유 인덱스가 저장되는 출력 참조.
	 * @param Level 기존 계정의 레벨이 저장되는 출력 참조.
	 * @return 로그인 처리 성공 시 0, 비밀번호 불일치·DB 삽입 실패·예외 발생 시 -1을 반환합니다.
	 * @note 기존 계정은 비밀번호 일치 여부를 검증하고, 신규 계정은 ACCOUNT와 CONCURRENTUSER 컬렉션에 문서를 생성합니다.
	 */
	int		ProcedureUserLogin(const std::string& google_uid, const std::string& pwd, std::string& szKey, int& Score, INT64& Index, int& Level);

	/**
	 * @brief DEVICE_SESSIONS 컬렉션에 계정-기기별 장기 재접속 세션 토큰을 저장(업서트)합니다.
	 *
	 * @param index 계정 고유 인덱스(INDEX).
	 * @param machine_id 기기 고유 식별자.
	 * @param token 서버가 발급한 장기 재접속 세션 토큰.
	 * @param email 계정 이메일.
	 * @param name 계정 표시 이름.
	 * @return 성공 시 0, 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int UpsertDeviceSession(int64_t index, const std::string& machine_id, const std::string& token, const std::string& email, const std::string& name);

	/**
	 * @brief DEVICE_SESSIONS 컬렉션에서 계정-기기 재접속 세션 토큰의 유효성을 검증합니다.
	 *
	 * @param index 계정 고유 인덱스(INDEX).
	 * @param machine_id 기기 고유 식별자.
	 * @param token 클라이언트가 제출한 장기 재접속 세션 토큰.
	 * @param out_email 검증 성공 시 저장된 이메일이 채워지는 출력 참조.
	 * @param out_name 검증 성공 시 저장된 이름이 채워지는 출력 참조.
	 * @return 유효하면 0, 일치하는 세션이 없으면 1, DB 예외 발생 시 -1을 반환합니다.
	 */
	int ValidateDeviceSession(int64_t index, const std::string& machine_id, const std::string& token, std::string& out_email, std::string& out_name);

	/**
	 * @brief 지정한 계정의 모든 개인 데이터(ACCOUNT, CAMERA, DEVICE_SESSIONS, PUSH_TOKENS, CONCURRENTUSER, SUBSCRIPTIONS, PURCHASE, QNS)를 영구 삭제합니다.
	 * @return 성공 시 0, 실패/예외 시 -1.
	 */
	int DeleteAccountData(int64_t index);

	/**
	 * @brief PUSH_TOKENS 컬렉션에 기기별 FCM 푸시 토큰을 저장(업서트)합니다.
	 *
	 * @param index 계정 고유 인덱스(INDEX).
	 * @param machine_id 기기 고유 식별자.
	 * @param fcm_token FCM 등록 토큰.
	 * @param platform 플랫폼 식별자(예: "android").
	 * @return 성공 시 0, 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int UpsertPushToken(int64_t index, const std::string& machine_id, const std::string& fcm_token, const std::string& platform, const std::string& email = "");

	/**
	 * @brief 지정한 계정에 등록된 다른 기기들의 FCM 푸시 토큰 목록을 조회합니다.
	 *
	 * @param index 계정 고유 인덱스(INDEX).
	 * @param exclude_machine_id 제외할 송신 기기(카메라) ID.
	 * @return FCM 토큰 문자열 목록. 예외 발생 시 빈 목록을 반환합니다.
	 */
	std::vector<std::string> GetAccountPushTokens(int64_t index, const std::string& exclude_machine_id);

	/**
	 * @brief 가족 공유 게스트 등의 이메일 목록에 매핑된 FCM 푸시 토큰 목록을 조회합니다.
	 */
	std::vector<std::string> GetPushTokensForEmails(const std::vector<std::string>& emails, const std::string& exclude_machine_id = "");

	/**
	 * @brief 새 방 ID를 발급받아 ROOMS와 ROOM_USERS 컬렉션에 방 및 생성자 정보를 등록합니다.
	 *
	 * @param room_name 생성할 방 이름.
	 * @param user_id 방을 생성하는 사용자 ID.
	 * @param user_name 방을 생성하는 사용자 이름.
	 * @return 생성된 방의 고유 ID. 생성 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int CreateRoom(const std::string& room_name, INT64 user_id, const std::string& user_name, int channel);

	/**
	 * @brief ROOMS 존재 여부를 확인한 뒤 ROOM_USERS 컬렉션에 사용자의 방 입장 정보를 기록합니다.
	 *
	 * @param room_id 입장할 방 ID.
	 * @param user_id 입장하는 사용자 ID.
	 * @param user_name 입장하는 사용자 이름.
	 * @return 입장 기록 성공 또는 이미 등록된 경우 0, 방이 없거나 삽입 실패·예외 발생 시 -1을 반환합니다.
	 * @note 방 ID 기반 해시 뮤텍스로 동일 방에 대한 동시 입장·퇴장을 직렬화합니다.
	 */
	int EnterRoom(int room_id, INT64 user_id, const std::string& user_name);

	/**
	 * @brief ROOM_USERS 컬렉션에서 사용자를 제거하고 남은 인원이 없으면 ROOMS 문서도 삭제합니다.
	 *
	 * @param room_id 퇴장할 방 ID.
	 * @param user_id 퇴장하는 사용자 ID.
	 * @param user_name 퇴장하는 사용자 이름.
	 * @return 퇴장 후 방에 다른 사용자가 남아 있으면 0, 마지막 사용자가 나가 방까지 삭제되면 1, 방이 없거나 예외 발생 시 -1을 반환합니다.
	 * @note 방 ID 기반 해시 뮤텍스로 동일 방에 대한 동시 입장·퇴장을 직렬화합니다.
	 */
	int LeaveRoom(int room_id, INT64 user_id, const std::string& user_name);

	/**
	 * @brief ROOM_MSG 컬렉션에 방 채팅 메시지를 저장합니다.
	 *
	 * @param room_id 메시지가 전송된 방 ID.
	 * @param user_id 메시지를 보낸 사용자 ID.
	 * @param user_name 메시지를 보낸 사용자 이름.
	 * @param msg 저장할 채팅 메시지 본문.
	 * @param time 메시지 작성 시각 문자열.
	 * @return 저장 성공 시 0, 삽입 실패 또는 예외 발생 시 -1을 반환합니다.
	 */
	int AddRoomMessage(int room_id, INT64 user_id, const std::string& user_name, const std::string& msg, const std::string& time,
		const std::vector<std::string>& photos = {}, const std::string& videoId = {}, const std::string& video = {});
	std::string LoadRoomVideo(int roomId, const std::string& videoId);

	/**
	 * @brief ROOM_MSG 컬렉션에서 최신순으로 방 채팅 메시지 목록을 조회합니다.
	 *
	 * @param room_id 조회 대상 방 ID.
	 * @param count 조회할 최대 메시지 개수 (기본값: 100).
	 * @return (사용자 ID, 작성자 이름, 방 ID, 시각 문자열, 메시지 본문) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 * @note 현재 구현에서는 room_id 필터를 적용하지 않고 ROOM_MSG 전체에서 Time 내림차순으로 최대 count건을 조회합니다.
	 */
	std::list<RoomChatRecord> LoadRoomMessage(int room_id, int count = 100);

	/**
	 * @brief ROOMS 컬렉션에 저장된 방 목록을 조회합니다.
	 *
	 * @param count 조회할 최대 방 개수 (기본값: 100).
	 * @return (방 ID, 방 이름, 비밀번호) 튜플 목록. 예외 발생 시 빈 목록을 반환합니다.
	 * @note 현재 구현에서는 count 제한을 적용하지 않고 ROOMS 컬렉션의 모든 문서를 조회합니다.
	 */
	std::list<tuple<int, string, string, int>> LoadRooms(int count = 100);

#pragma region OMOK_FEATURE
	struct RankRecord
	{
		int rank = 0;
		int level = 0;
		int win = 0;
		int lose = 0;
		int draw = 0;
		int64_t index = 0;
		std::string name;
		std::string picUri;
		std::string country;
	};

	/**
	 * @brief ACCOUNT 컬렉션을 승수(Win) 내림차순으로 정렬해 RANK 컬렉션을 갱신하고 각 계정의 Rank를 업데이트합니다.
	 */
	int CalcRank(int count = 100);

	/**
	 * @brief RANK 컬렉션에서 순위 목록을 조회합니다.
	 */
	std::vector<RankRecord> RequestRank(int count = 100);

	/**
	 * @brief ACCOUNT 컬렉션에서 지정한 사용자의 승/패/무, 레벨, 점수를 갱신합니다.
	 */
	int UpdaetPlayerScore(int64_t Index, int Win, int Lose, int Draw, int Level, int Score);

	/**
	 * @brief ACCOUNT 컬렉션에서 지정한 사용자의 오목 전적(Rank, Score, Win, Lose, Draw, Level, Name)을 조회합니다.
	 */
	bool GetOmokStats(int64_t Index, int& Rank, int& Score, int& Win, int& Lose, int& Draw, int& Level, std::string& Name);

	/**
	 * @brief ACCOUNT 컬렉션에 사용자의 프로필 정보(PictureUrl, Locale, Name)를 갱신합니다.
	 */
	void UpdateAccountProfile(int64_t Index, const std::string& pictureUrl, const std::string& locale, const std::string& defaultName);
#pragma endregion OMOK_FEATURE

#pragma region SAFE_FEATURE
	// 자녀 안심앱의 가족 (구현: MongoDB_Safe.cpp). 계정 하나는 가족 하나에만 속한다.
	//   SAFE_MEMBERS: _id = 계정 번호, FamilyId, Role, Name, JoinedAtMs
	//                 자녀는 LocationState, Latitude, Longitude, Accuracy, LocatedAtMs (마지막 위치 하나). 가족에서 나가면 함께 지워진다
	//                 ZoneStates = { 안심 구역 번호: 안에 있는지 }, SosState, SosAtMs, SosSeenBy
	//   SAFE_ZONES: _id = 안심 구역 번호, FamilyId, Name, Latitude, Longitude, Radius
	//   SAFE_PUSH_TOKENS: _id = FCM 토큰, INDEX = 계정 번호, UpdatedAtMs (CCA 가 쓰는 PUSH_TOKENS 와 섞이지 않게 따로 둔다)
	//   SAFE_INVITES: _id = 초대 코드, FamilyId, Role, CreatedBy, InviterName, ExpiresAtMs
	// Role 은 SAFE.proto 의 SAFE_ROLE (1 = 부모, 2 = 자녀), LocationState 는 SAFE_LOCATION_STATE (1 = 켜짐, 2 = 꺼짐), SosState 는 SAFE_SOS_STATE
	struct SafeLocation
	{
		int state = 0;
		double latitude = 0;
		double longitude = 0;
		double accuracy = 0;
		int64_t measuredAtMs = 0;	// 0 = 위치를 받은 적 없음
	};

	struct SafeSos
	{
		int state = 0;
		int64_t raisedAtMs = 0;
		std::string seenBy;
	};

	struct SafeZone
	{
		std::string id;
		std::string familyId;
		std::string name;
		double latitude = 0;
		double longitude = 0;
		int radius = 0;
	};

	// 안심 구역 번호 → 안에 있는지. 아직 판단한 적 없는 구역은 들어 있지 않다.
	typedef std::map<std::string, bool> SafeZoneStates;

	struct SafeMember
	{
		int64_t index = -1;
		std::string familyId;
		int role = 0;
		std::string name;
		int64_t joinedAtMs = 0;
		SafeLocation location;
		SafeZoneStates zoneStates;
		SafeSos sos;
	};

	struct SafeInvite
	{
		std::string familyId;
		int role = 0;
		int64_t createdBy = -1;
		std::string inviterName;
	};

	/** @brief 계정의 가족 정보를 찾습니다. 0 = 찾음, 1 = 가족 없음, -1 = DB 오류 */
	int SafeFindMember(int64_t index, SafeMember& out);

	/** @brief 가족 구성원을 참여한 순서로 조회합니다. 0 = 성공, -1 = DB 오류 */
	int SafeListMembers(const std::string& familyId, std::vector<SafeMember>& out);

	/** @brief 부모 한 명으로 새 가족을 만듭니다. 0 = 성공, 1 = 이미 가족이 있음, -1 = DB 오류 */
	int SafeCreateFamily(int64_t index, const std::string& name);

	/** @brief 초대 코드를 저장하고, 같은 사람이 전에 만든 코드는 지웁니다. 0 = 성공, 1 = 이미 쓰이는 코드, -1 = DB 오류 */
	int SafeCreateInvite(const std::string& code, const SafeInvite& invite, int validSeconds);

	/** @brief 유효한 초대 코드를 조회합니다 (사용하지 않음). 0 = 찾음, 1 = 없거나 지남, -1 = DB 오류 */
	int SafeFindInvite(const std::string& code, SafeInvite& out);

	/**
	 * @brief 초대 코드를 한 번 사용해 가족에 참여합니다.
	 * @return 0 = 성공, 1 = 쓸 수 없는 코드, 2 = 이미 가족이 있음, 3 = 인원 초과, -1 = DB 오류
	 */
	int SafeJoin(const std::string& code, int64_t index, const std::string& name, int maxMembers);

	/** @brief 가족에서 나갑니다. 남은 부모가 없으면 가족과 초대 코드를 모두 지웁니다. 0 = 성공, 1 = 가족 없음, -1 = DB 오류 */
	int SafeLeave(int64_t index);

	/**
	 * @brief 자녀의 위치와 안심 구역 상태를 저장합니다. measuredAtMs 가 0 이면 공유 상태만 바꾸고 마지막 좌표와 구역 상태는 둡니다.
	 * @return 0 = 성공, 1 = 이 가족의 자녀가 아님, -1 = DB 오류
	 */
	int SafeSetLocation(int64_t index, const std::string& familyId, const SafeLocation& location, const SafeZoneStates& zoneStates);

	/** @brief 가족의 안심 구역을 만든 순서로 조회합니다. 0 = 성공, -1 = DB 오류 */
	int SafeListZones(const std::string& familyId, std::vector<SafeZone>& out);

	/** @brief 안심 구역을 추가합니다 (zone.id 는 새로 정함). 0 = 성공, 1 = 가족이 없어짐, 2 = 개수 초과, -1 = DB 오류 */
	int SafeAddZone(const SafeZone& zone, int maxZones);

	/** @brief 안심 구역을 지웁니다. 이미 없어도 성공입니다. 0 = 성공, -1 = DB 오류 */
	int SafeDeleteZone(const std::string& familyId, const std::string& zoneId);

	/** @brief 자녀의 SOS 를 켭니다. 0 = 성공, 1 = 가족의 자녀가 아님, -1 = DB 오류 */
	int SafeRaiseSos(int64_t index, int state);

	/** @brief 켜져 있는 SOS 를 끝냅니다. 0 = 성공, 1 = 켜진 SOS 가 없음, -1 = DB 오류 */
	int SafeCloseSos(int64_t index, const std::string& familyId, int activeState, int newState, const std::string& seenBy);

	/** @brief 폰의 FCM 토큰을 이 계정 것으로 저장합니다. 0 = 성공, -1 = DB 오류 */
	int SafeSavePushToken(int64_t index, const std::string& token);

	/** @brief 계정들의 FCM 토큰을 모두 조회합니다. 0 = 성공, -1 = DB 오류 */
	int SafeListPushTokens(const std::vector<int64_t>& indexes, std::vector<std::string>& out);

	/** @brief 더는 쓸 수 없는 FCM 토큰을 지웁니다. 0 = 성공, -1 = DB 오류 */
	int SafeRemovePushToken(const std::string& token);
#pragma endregion SAFE_FEATURE

#pragma region QUIZ_FEATURE
	// 성경 퀴즈의 오늘의 퀴즈 (구현: MongoDB_Quiz.cpp). 날짜는 한국 시간이고 20270102 처럼 쓴다.
	//   QUIZ_DAILY: _id = "날짜:계정 번호", INDEX = 계정 번호, Correct, TimeMs
	//   QUIZ_USERS: _id = 계정 번호, Name (별명을 정한 사람만), Streak, LastDate
	struct QuizUser
	{
		std::string name;
		int streak = 0;		// lastDate 까지 이어서 푼 날 수
		int lastDate = 0;
	};

	struct QuizRank
	{
		int64_t index = -1;
		int rank = 0;		// 0 = 기록 없음
		std::string name;
		int correct = 0;
		int64_t timeMs = 0;
		int days = 0;
	};

	struct QuizRanking
	{
		std::vector<QuizRank> top;
		QuizRank mine;
		int players = 0;
	};

	/** @brief 별명과 이어서 푼 날 수를 찾습니다. 0 = 찾음, 1 = 없음, -1 = DB 오류 */
	int QuizFindUser(int64_t index, QuizUser& out);

	/** @brief 랭킹에 나올 별명을 저장합니다. 0 = 성공, -1 = DB 오류 */
	int QuizSetName(int64_t index, const std::string& name);

	/**
	 * @brief 하루의 기록을 저장하고 이어서 푼 날 수를 고칩니다.
	 * @param previousDate date 의 전날
	 * @return 0 = 저장함, 1 = 그날 기록이 이미 있어 저장하지 않음, -1 = DB 오류
	 */
	int QuizSaveResult(int date, int previousDate, int64_t index, int correct, int timeMs);

	/** @brief 기간의 기록을 더해 순위를 냅니다 (맞힌 수가 많고 시간이 짧은 순서). limit 이 0 이면 내 순위와 사람 수만. 0 = 성공, -1 = DB 오류 */
	int QuizGetRanking(int firstDate, int lastDate, int64_t index, int limit, QuizRanking& out);

	/** @brief 기록과 별명을 모두 지웁니다. 0 = 성공, -1 = DB 오류 */
	int QuizDeleteUser(int64_t index);
#pragma endregion QUIZ_FEATURE
};

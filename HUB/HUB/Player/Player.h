#pragma once

#include <algorithm>
#include <mutex>
#include "GSObject.h"
#include "Character.h"
					 
	
typedef GSNetwork::GSObject::GSObject GSObject;


/**
 * @brief HUB 서버에 접속한 개별 사용자(기기)의 세션, 계정, 참여 방 및 구매 정보를 관리하는 클래스입니다.
 */
class Player : public GSObject 
{
public:

	/**
	 * @brief 기본 채널(1) 및 초기 세션 필드 값으로 Player 인스턴스를 생성합니다.
	 */
	Player(void);

	/**
	 * @brief Player 인스턴스의 가상 소멸자입니다.
	 */
	virtual ~Player(void);

	/**
	 * @brief 플레이어의 계정 프로필 및 원격 UDP 엔드포인트 정보를 보관하는 중첩 클래스입니다.
	 */
	class Account
	{
	public:
		/**
		 * @brief 원격 UDP 포트를 0으로 초기화하며 Account 객체를 생성합니다.
		 */
		Account() { RemoteUdpPort = 0; }

		/**
		 * @brief Account 객체를 소멸합니다.
		 */
		~Account() {}

		/**
		 * @brief 계정 사용자 이름 참조를 반환합니다.
		 *
		 * @return 계정 이름 문자열 참조.
		 */
		std::string& GetName() { return m_Name;	}

		/**
		 * @brief 계정 사용자 이름을 설정합니다.
		 *
		 * @param _Name 설정할 계정 이름 문자열.
		 */
		void SetName(const std::string& _Name) { m_Name = _Name; }

		/**
		 * @brief 플랫폼 식별자 참조를 반환합니다.
		 *
		 * @return 플랫폼 ID 문자열 참조.
		 */
		std::string& GetFlatformId() { return m_FlatformId; }

		/**
		 * @brief 플랫폼 식별자를 설정합니다.
		 *
		 * @param _FlatformId 설정할 플랫폼 ID 문자열.
		 */
		void SetFlatformId(const std::string& _FlatformId) { m_FlatformId = _FlatformId; }

		/**
		 * @brief 계정 이메일 주소 참조를 반환합니다.
		 *
		 * @return 이메일 문자열 참조.
		 */
		std::string& GetEMail() { return m_EMail; }

		/**
		 * @brief 계정 이메일 주소를 설정합니다.
		 *
		 * @param _EMail 설정할 이메일 문자열.
		 */
		void SetEMail(const std::string& _EMail) { m_EMail = _EMail; }

		/**
		 * @brief 프로필 이미지 URL 참조를 반환합니다.
		 *
		 * @return 프로필 이미지 URL 문자열 참조.
		 */
		std::string& GetPicture_url() { return m_Picture_url; }

		/**
		 * @brief 프로필 이미지 URL을 설정합니다.
		 *
		 * @param _Picture_url 설정할 프로필 이미지 URL 문자열.
		 */
		void SetPicture_url(const std::string& _Picture_url) { m_Picture_url = _Picture_url; }

	private:

		std::string m_Name;
		std::string m_FlatformId;
		std::string m_EMail;
		std::string m_Picture_url;
	
	public:

		std::string RemoteUdpAddress;
		int			RemoteUdpPort;

	};

	/**
	 * @brief 플레이어가 속한 채널 ID를 설정합니다.
	 *
	 * @param _id 설정할 채널 ID.
	 */
	VOID SetChannel(DWORD _id);

	/**
	 * @brief 플레이어가 속한 채널 ID를 반환합니다.
	 *
	 * @return 현재 채널 ID.
	 */
	DWORD GetChannel();

	/**
	 * @brief Front 서버에서 부여한 유저 세션 ID(frontSid)를 설정합니다.
	 *
	 * @param _id 설정할 Front 유저 세션 ID.
	 */
	void SetFrontSid(DWORD _id);

	/**
	 * @brief Front 서버에서 부여한 유저 세션 ID(frontSid)를 반환합니다.
	 *
	 * @return 현재 Front 유저 세션 ID.
	 */
	DWORD GetFrontSid();

	/**
	 * @brief 플레이어가 연결된 Front 프록시 소켓 ID(frontId)를 설정합니다.
	 *
	 * @param _id 설정할 Front 프록시 ID.
	 */
	void SetFront(DWORD _id);

	/**
	 * @brief 플레이어가 연결된 Front 프록시 소켓 ID(frontId)를 반환합니다.
	 *
	 * @return 현재 Front 프록시 ID.
	 */
	DWORD GetFront();


	/**
	 * @brief 플레이어와 연결된 페어 세션 ID를 반환합니다.
	 *
	 * @return 페어 세션 ID(해제 상태에서는 ULONG_MAX).
	 */
	DWORD GetPair();

	/**
	 * @brief 플레이어와 연결된 페어 세션 ID를 원자적으로 설정합니다.
	 *
	 * @param pPair 설정할 페어 세션 ID.
	 */
	void SetPair(DWORD pPair);

	/**
	 * @brief 플레이어 객체 재사용을 위해 페어 세션 ID를 0으로 초기화합니다.
	 */
	void Initialize();

	/**
	 * @brief 플레이어가 참여 중인 방 목록에서 지정한 방 ID를 제거합니다.
	 *
	 * @param _id 제거할 방 ID.
	 * @note 내부 락(m_RoomLock)으로 스레드 안전하게 동기화됩니다.
	 */
	VOID DelRoom(DWORD _id);

	/**
	 * @brief 플레이어가 참여 중인 방 목록에 지정한 방 ID를 추가합니다.
	 *
	 * @param _id 추가할 방 ID.
	 * @note 내부 락(m_RoomLock)으로 스레드 안전하게 동기화됩니다.
	 */
	VOID SetRoom(DWORD _id);

	/**
	 * @brief 플레이어가 현재 참여 중인 방 ID 집합의 복사본을 반환합니다.
	 *
	 * @return 참여 중인 방 ID 집합(std::set<DWORD>).
	 * @note 내부 락(m_RoomLock)으로 스레드 안전하게 복사하여 반환합니다.
	 */
	std::set<DWORD> GetRoom();

	/**
	 * @brief 플레이어 표시 이름 참조를 반환합니다.
	 *
	 * @return 플레이어 이름 문자열 참조.
	 */
	std::string& GetName();

	/**
	 * @brief 플레이어 표시 이름을 설정합니다.
	 *
	 * @param _Name 설정할 플레이어 이름 문자열.
	 */
	void SetName(const std::string& _Name);


	/**
	 * @brief MongoDB 계정의 고유 인덱스(DB INDEX)를 설정합니다.
	 *
	 * @param _id 설정할 DB 계정 인덱스.
	 */
	VOID SetDBIndex(DWORD _id);

	/**
	 * @brief MongoDB 계정의 고유 인덱스(DB INDEX)를 반환합니다.
	 *
	 * @return 현재 DB 계정 인덱스.
	 */
	DWORD GetDBIndex();

	/**
	 * @brief 클라이언트 기기(카메라) 이름 참조를 반환합니다.
	 *
	 * @return 기기 이름 문자열 참조.
	 */
	std::string& GetMachineName();

	/**
	 * @brief 클라이언트 기기(카메라) 이름을 설정합니다.
	 *
	 * @param _MachineName 설정할 기기 이름 문자열.
	 */
	void SetMachineName(const std::string& _MachineName);

	/**
	 * @brief 클라이언트 기기 고유 ID 참조를 반환합니다.
	 *
	 * @return 기기 고유 ID 문자열 참조.
	 */
	std::string& GetMachineId();

	/**
	 * @brief 클라이언트 기기 고유 ID를 설정합니다.
	 *
	 * @param _MachineId 설정할 기기 고유 ID 문자열.
	 */
	void SetMachineId(const std::string& _MachineId);

	Account		m_Account;
	Character m_Char[1];
	std::atomic<DWORD>		m_AliveTime{0};


private:

	std::atomic<DWORD>       m_PairSessionId{0};
	DWORD		m_ChannelId;

	DWORD		m_FrontId;
	DWORD       m_FrontSid;

	DWORD		m_DBId;

	CGSLock m_RoomLock;
	std::set<DWORD>		m_RoomNumbers;

	std::string			m_Name;

	std::string			m_MachineName;
	std::string			m_MachineId;

public:
	std::string			m_Email;
	std::string			m_Token;
	std::string			m_Ip;			// 사설(로컬) IP — 클라이언트가 보고
	int					m_DirectPort = 0;	// 카메라 다이렉트 접속 대기 포트 (0 = 미지원)
	std::atomic<int>	m_BatteryLevel{-1};	// 최근 보고된 기기 배터리 % (-1 = 미확인)


	mutable std::mutex m_PurchaseLock;
	std::list<std::string> m_PurchaseList;

	static constexpr bool kForceUnlockPremiumForTest = false; // 테스트용 프리미엄 전체 해제 (출시 시 false 로 전환)
	static constexpr const char* kPremiumProductId = "cca_premium_monthly";
	static constexpr int kFreeMaxCameras = 1;
	static constexpr int kPremiumMaxCameras = 5;
	static constexpr int kFreeMaxStreamMinutes = 30;
	static constexpr int kPremiumMaxStreamMinutes = 0;

	void SetPurchaseList(std::list<std::string> purchases)
	{
		std::lock_guard<std::mutex> lock(m_PurchaseLock);
		m_PurchaseList = std::move(purchases);
	}

	void AddPurchase(const std::string& purchaseId)
	{
		std::lock_guard<std::mutex> lock(m_PurchaseLock);
		if (std::find(m_PurchaseList.begin(), m_PurchaseList.end(), purchaseId) == m_PurchaseList.end())
			m_PurchaseList.push_back(purchaseId);
	}

	bool IsPremium() const
	{
		if (kForceUnlockPremiumForTest)
			return true;
		std::lock_guard<std::mutex> lock(m_PurchaseLock);
		return !m_PurchaseList.empty();
	}
	int GetMaxCameras() const { return IsPremium() ? kPremiumMaxCameras : kFreeMaxCameras; }
	int GetMaxStreamMinutes() const { return IsPremium() ? kPremiumMaxStreamMinutes : kFreeMaxStreamMinutes; }

};

typedef boost::shared_ptr<Player> PlayerPtr;


#define PLAYER		Player 
#define PLAYER_PTR	PlayerPtr 
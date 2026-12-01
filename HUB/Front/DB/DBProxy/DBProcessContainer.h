#pragma once



/**
 * @brief 여러 CDBProcessCer 인스턴스를 ID별로 관리하는 싱글톤 컨테이너 클래스입니다.
 */
class DBProcessContainer : public IContainer<DBPROCESS_CER_PTR>, public Singleton<DBProcessContainer>
{
public:

	/**
	 * @brief DBProcessContainer 인스턴스를 생성하고 MongoDB 활성화 로그를 출력합니다.
	 */
	DBProcessContainer(void);

	/**
	 * @brief DBProcessContainer 인스턴스를 소멸합니다.
	 */
	~DBProcessContainer(void);

	/**
	 * @brief DB 프로세스 객체를 ID 키로 컨테이너에 등록합니다.
	 *
	 * @param pObj 등록할 CDBProcessCer 스마트 포인터.
	 * @return 항상 true(TRUE)를 반환합니다.
	 */
	virtual bool Add(DBPROCESS_CER_PTR &pObj);

	/**
	 * @brief 지정한 DB 프로세스 객체를 컨테이너에서 제거합니다.
	 *
	 * @param pObj 제거할 CDBProcessCer 스마트 포인터.
	 * @return 해당 ID가 존재하여 제거했으면 true(TRUE), 없으면 false(FALSE)를 반환합니다.
	 */
	virtual bool Del(DBPROCESS_CER_PTR &pObj);

	/**
	 * @brief 지정한 ID에 해당하는 DB 프로세스 객체를 검색합니다.
	 *
	 * @param Id 조회할 DB 프로세스의 식별자.
	 * @return 일치하는 DBPROCESS_CER_PTR. 없으면 빈 스마트 포인터를 반환합니다.
	 */
	virtual DBPROCESS_CER_PTR Search(INT64 Id);

	//로그인아웃 처리는 고정해야할 필요가 있다.
	//id에 의해 분할되면 멀티 쓰레드 동기화 문제가 발생할 가능성이 존재한다.
	/**
	 * @brief 컨테이너에 등록된 첫 번째 DB 프로세스 핸들을 반환합니다.
	 *
	 * @return 첫 번째 요소의 DBPROCESS_CER_PTR. 컨테이너가 비어 있으면 빈 스마트 포인터를 반환합니다.
	 * @note 로그인·로그아웃 등 직렬화가 필요한 작업에서 고정 핸들을 얻기 위해 사용합니다.
	 */
	DBPROCESS_CER_PTR GetFirstHandle();

	/**
	 * @brief 컨테이너에 등록된 모든 DB 프로세스의 Initalize()를 순차 호출합니다.
	 */
	void TryConnect();

	/**
	 * @brief 지정한 개수만큼 CDBProcessCer 인스턴스를 생성해 등록한 뒤 TryConnect()를 호출합니다.
	 *
	 * @param Count 생성할 DB 프로세스 인스턴스 개수.
	 * @note 각 인스턴스 ID는 MSG_TYPE_DB_1부터 순차적으로 부여됩니다.
	 */
	void Initialize(INT Count);

	std::map<DWORD,DBPROCESS_CER_PTR> m_List;
};

#define DBPROCESSCONTAINER_CER Singleton<DBProcessContainer>::Instance()
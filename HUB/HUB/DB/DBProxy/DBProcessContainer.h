#pragma once



/**
 * @brief 복수의 CDBProcessCer 핸들을 DB 큐 ID 기준으로 보관하고 초기화하는 싱글톤 컨테이너 클래스입니다.
 */
class DBProcessContainer : public IContainer<DBPROCESS_CER_PTR>, public Singleton<DBProcessContainer>
{
public:

	/**
	 * @brief DBProcessContainer 인스턴스를 생성합니다.
	 */
	DBProcessContainer(void);

	/**
	 * @brief DBProcessContainer 인스턴스를 소멸합니다.
	 */
	~DBProcessContainer(void);

	/**
	 * @brief DB 프로세스 객체를 ID 키로 m_List에 등록합니다.
	 *
	 * @param pObj 등록할 DB 프로세스 스마트 포인터 참조.
	 * @return 등록 완료 후 항상 TRUE를 반환합니다.
	 */
	virtual bool Add(DBPROCESS_CER_PTR &pObj);

	/**
	 * @brief m_List에서 지정한 DB 프로세스 객체를 제거합니다.
	 *
	 * @param pObj 제거할 DB 프로세스 스마트 포인터 참조.
	 * @return 제거에 성공하면 TRUE, 존재하지 않으면 FALSE를 반환합니다.
	 */
	virtual bool Del(DBPROCESS_CER_PTR &pObj);

	/**
	 * @brief 지정한 ID에 해당하는 DB 프로세스 객체를 m_List에서 조회합니다.
	 *
	 * @param Id 검색할 DB 프로세스 ID.
	 * @return 일치하는 DBPROCESS_CER_PTR. 존재하지 않으면 빈 스마트 포인터를 반환합니다.
	 */
	virtual DBPROCESS_CER_PTR Search(INT64 Id);

	/**
	 * @brief m_List에 등록된 첫 번째 DB 프로세스 핸들을 반환합니다.
	 *
	 * @return 첫 번째 DBPROCESS_CER_PTR. 컨테이너가 비어 있으면 빈 스마트 포인터를 반환합니다.
	 * @note 로그인·로그아웃 등 멀티스레드 직렬화가 필요한 작업에서 고정 핸들을 얻을 때 사용합니다.
	 */
	//로그인아웃 처리는 고정해야할 필요가 있다.
	//id에 의해 분할되면 멀티 쓰레드 동기화 문제가 발생할 가능성이 존재한다.
	DBPROCESS_CER_PTR GetFirstHandle();

	/**
	 * @brief m_List에 등록된 모든 DB 프로세스 객체에 대해 Initalize()를 호출합니다.
	 */
	void TryConnect();

	/**
	 * @brief 지정한 개수만큼 CDBProcessCer 객체를 생성해 등록하고 초기 연결을 수행합니다.
	 *
	 * @param Count 생성할 DB 프로세스 객체 개수(ID는 MSG_TYPE_DB_1부터 순차 부여).
	 */
	void Initialize(INT Count);

	std::map<DWORD,DBPROCESS_CER_PTR> m_List;
};

#define DBPROCESSCONTAINER_CER Singleton<DBProcessContainer>::Instance()
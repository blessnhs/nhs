#pragma once

#include "IGSContainer.h"
#include "DBProcess.h"
#include "SingleTonHolder.h"

#include <list>

namespace GSNetwork	{	namespace DBProcessContainer	{

/**
 * @brief ID를 키로 여러 CDBProcess 인스턴스를 보관·검색하고 연결을 관리하는 싱글턴 컨테이너 클래스입니다.
 */
class DBProcessContainer : public IContainer<DBPROCESS_PTR>, public Singleton<DBProcessContainer>
{
public:

	/**
	 * @brief DBProcessContainer 객체를 생성합니다.
	 */
	DBProcessContainer(void);

	/**
	 * @brief DBProcessContainer 객체를 소멸합니다.
	 */
	~DBProcessContainer(void);

	/**
	 * @brief CDBProcess 스마트 포인터를 객체 ID를 키로 내부 맵에 등록합니다.
	 *
	 * @param pObj 등록할 DBPROCESS_PTR 참조.
	 * @return 항상 true(TRUE)를 반환합니다.
	 */
	virtual bool Add(DBPROCESS_PTR &pObj);

	/**
	 * @brief 객체 ID에 해당하는 CDBProcess 항목을 내부 맵에서 제거합니다.
	 *
	 * @param pObj 제거할 DBPROCESS_PTR 참조.
	 * @return 항목을 찾아 제거하면 true(TRUE), 존재하지 않으면 false(FALSE).
	 */
	virtual bool Del(DBPROCESS_PTR &pObj);

	/**
	 * @brief 지정한 ID에 매핑된 CDBProcess 스마트 포인터를 검색합니다.
	 *
	 * @param Id 검색할 DB 프로세스의 고유 ID.
	 * @return 일치하는 DBPROCESS_PTR. 찾지 못하면 빈 스마트 포인터를 반환합니다.
	 */
	virtual DBPROCESS_PTR Search(INT64 Id);

	/**
	 * @brief 컨테이너에 등록된 모든 CDBProcess 항목을 순회하여 연결 초기화 절차를 수행합니다.
	 *
	 * @note 현재 구현에서는 각 항목의 Initalize 호출부가 주석 처리되어 있습니다.
	 */
	void TryConnect();

	/**
	 * @brief DB 프로세스 컨테이너를 초기화하고 TryConnect를 호출합니다.
	 */
	void Initialize();

	std::map<INT64,DBPROCESS_PTR> m_List;
};

}	}

#define DBPROCESSCONTAINER Singleton<GSNetwork::DBProcessContainer::DBProcessContainer>::Instance()
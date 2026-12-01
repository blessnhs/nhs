#pragma once

namespace GSNetwork	{	namespace GSObject	{	

/**
 * @brief 고유 식별자(ID)를 보유하는 GSNetwork의 최상위 기본 객체 클래스입니다.
 */
class GSObject
{
public:
	/**
	 * @brief GSObject 객체를 생성합니다.
	 */
	GSObject(void);

	/**
	 * @brief GSObject 객체를 소멸합니다.
	 */
	virtual ~GSObject(void);

	/**
	 * @brief 객체의 고유 식별자(ID)를 설정합니다.
	 *
	 * @param _Id 설정할 객체 고유 식별자.
	 */
	void SetId(unsigned long _Id)
	{
		m_Id = _Id; 
	}

	/**
	 * @brief 객체의 고유 식별자(ID)를 반환합니다.
	 *
	 * @return 현재 객체에 설정된 고유 식별자.
	 */
	unsigned long GetId() { return m_Id; }

protected:

	unsigned long m_Id;
};

}	}

#define GSOBJECT GSNetwork::GSObject::GSObject 
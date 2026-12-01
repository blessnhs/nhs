#pragma once

#include "IHandler.h"
#include <boost/shared_ptr.hpp>

namespace GSNetwork	{
		
/**
 * @brief 워커 스레드 큐를 통해 전달·실행되는 메시지의 공통 메타데이터와 실행 훅을 정의하는 기본 클래스입니다.
 */
class IMessage : public GSNetwork::GSObject::GSObject	
{
public:
	/**
	 * @brief 메시지 페이로드(`Message`)와 핸들러 포인터(`pHandler`)를 `NULL`로 초기화합니다.
	 */
	IMessage() { Message = NULL; pHandler = NULL; }
	/**
	 * @brief 메시지 객체의 가상 소멸자입니다.
	 */
	virtual ~IMessage(){}

	IHandler<boost::shared_ptr<IMessage>>	*pHandler;
	LPVOID		Message;
	int			Type;
	int			SubType;

	/**
	 * @brief 파생 메시지 클래스가 실제 작업 로직을 구현하는 가상 실행 메서드입니다.
	 *
	 * @param Param 작업 실행 시 전달되는 추가 컨텍스트 포인터.
	 * @note 기본 구현은 아무 동작도 수행하지 않습니다.
	 */
	virtual void Execute(LPVOID Param){};

};


}

#define IMESSAGE GSNetwork::IMessage

typedef boost::shared_ptr<GSNetwork::IMessage> IMessagePtr;

#pragma once

#include "IProcess.h"
#include "MessageMapDef.h"
#include "GSClient.h"

namespace GSNetwork {	namespace IServerProcess	{

/**
 * @brief 서버 간 연결(`GSCLIENT`)의 패킷 및 서버 등록 프로토콜 처리를 위한 기반 프로세서 클래스입니다.
 */
class IServerProcess : public IProcess<GSCLIENT>
{
public:
	/**
	 * @brief 서버 패킷 처리기를 생성합니다.
	 */
	IServerProcess(void);
	/**
	 * @brief 서버 패킷 처리기를 파괴합니다.
	 */
	~IServerProcess(void);

	/**
	 * @brief 서버 등록 요청 패킷을 처리합니다.
	 *
	 * @param Data 수신된 요청 패킷 데이터 포인터.
	 * @param Length 수신된 요청 데이터의 바이트 길이.
	 * @note 현재 기본 구현은 비어 있습니다(구현부가 주석 처리됨).
	 */
	VOID REGIST_SVR_REQ(LPVOID Data,DWORD Length);

	/**
	 * @brief 서버 등록 응답 패킷을 처리합니다.
	 *
	 * @param Data 수신된 응답 패킷 데이터 포인터.
	 * @param Length 수신된 응답 데이터의 바이트 길이.
	 * @note 현재 기본 구현은 비어 있습니다(구현부가 주석 처리됨).
	 */
	VOID REGIST_SERVER_RES(LPVOID Data,DWORD Length);
};

}	}
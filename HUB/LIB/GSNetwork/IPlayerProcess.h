#pragma once

#include "IProcess.h"
#include "MessageMapDef.h"
#include "GSClient.h"

namespace GSNetwork {	namespace IPlayerProcess	{

/**
 * @brief 플레이어 세션의 패킷 처리를 담당하는 프로세서 기반 클래스입니다.
 *
 * @note `IProcess<int>`를 상속하며, 파생 클래스에서 실제 TCP/UDP 패킷 처리 메서드를 구현합니다.
 */
class IPlayerProcess : public IProcess<int>
{
public:
	/**
	 * @brief 플레이어 패킷 처리기를 생성합니다.
	 */
	IPlayerProcess(void);
	/**
	 * @brief 플레이어 패킷 처리기를 파괴합니다.
	 */
	~IPlayerProcess(void);
};

}	}

#define PLAYERPROCESS GSNetwork::IPlayerProcess::IPlayerProcess
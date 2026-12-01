#pragma once

#include "./IMessage.h"

namespace GSNetwork	{

	class GSAllocator;

	/**
	 * @brief 플레이어 관련 데이터베이스 쿼리 요청을 처리하는 템플릿 메시지 클래스 전방 선언입니다.
	 *
	 * @note 실제 템플릿 정의 및 특수화(예: RequestPlayerAuth)는 MSG_PLAYER_QUERY.hpp에 구현되어 있습니다.
	 */
	template<class T>
	class MSG_PLAYER_QUERY ;

}

#include "MSG_PLAYER_QUERY.hpp"
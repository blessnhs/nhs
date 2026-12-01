#pragma once

#include "ICommand.h"
#include "./IMessage.h"

namespace GSNetwork	{

/**
 * @brief 데이터베이스 쿼리 실행 결과를 대상 클라이언트 세션(OnResponse)으로 전달하는 템플릿 응답 메시지 클래스 전방 선언입니다.
 *
 * @note 실제 템플릿 정의는 MSG_PLAYER_QUERY_RES.hpp에 구현되어 있습니다.
 */
template<class T>
class MSG_PLAYER_QUERY_RES;

}

#include "MSG_PLAYER_QUERY_RES.hpp"
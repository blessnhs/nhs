#include "StdAfx.h"
#include "PacketRegistry.h"

// =====================================================================
// 새 패킷 핸들러는 여기에 추가한다. (tools/add_packet 이 자동으로 뒤에 붙임)
// 기존 패킷은 분야별 파일에 있다:
//   HubPackets_Account.cpp / HubPackets_Room.cpp / HubPackets_Camera.cpp / HubPackets_Board.cpp
// 사용법은 Server/PacketRegistry.h 상단 주석 참고.
//
// 예)
// HUB_PACKET(FOO_REQ)
// {
//     FOO_RES res;
//     res.set_var_code(Success);
//     REPLY(res);
// }
// =====================================================================

using namespace google;

// ---- add_packet.py: 아래에 자동 추가 ----

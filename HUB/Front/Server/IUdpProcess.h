#pragma once

#include "IProcess.h"
#include "MessageMapDef.h"
#include "IPlayerProcess.h"

// =====================================================================
// UDP Front 중계 (2026-12-02)
//
//   카메라 앱 ─UDP─▶ Front(TCP 포트+1) ─UDP─▶ 시청자 앱      (HUB 를 거치지 않음)
//
//   1. 시청자가 CAMERA_WAKE_UP_REQ → HUB 가 64비트 토큰 생성 → Front 에 UDP_RELAY_ALLOW(토큰) (내부 TCP)
//      카메라/시청자에게는 CAMERA_WAKE_UP_RES.var_udp_token 으로 같은 토큰 전달
//   2. 양쪽이 UDP REG(토큰, 역할) 를 보내면 Front 가 각자의 공인 IP:포트(+ 받은 UDP 포트)를 기록하고 ACK
//   3. 카메라 DATA → 시청자, 시청자 CTRL(키프레임 요청/수신 확인) → 카메라 로 그대로 넘긴다 (내용 해석 안 함)
//   4. 등록된 주소에서 온 패킷만 중계 (반사 공격 방지). 30초 동안 아무 패킷도 없으면 세션 삭제
//
//   UDP 패킷 = GSPacketUDP 헤더 [WORD 전체길이][WORD main][WORD sub][DWORD 순번] + payload
//   payload 앞 8바이트는 항상 토큰(uint64, little-endian)
// =====================================================================
namespace FrontUdpRelay
{
	enum : WORD
	{
		UDP_REG = 100,		// 앱 → Front : [u64 token][u8 role 0=카메라 1=시청자]([u32 localIp4][u16 localPort]) (연결 유지 겸용)
		UDP_REG_ACK = 101,	// Front → 앱 : [u64 token][u8 role][u8 ok 1=등록됨 0=토큰 모름(아직 ALLOW 전)]
		UDP_DATA = 102,		// 카메라 → Front → 시청자 : [u64 token][영상 조각...]
		UDP_CTRL = 103,		// 시청자 → Front → 카메라 : [u64 token][u8 type ...]
		UDP_BYE = 105,		// 앱 → Front : [u64 token][u8 role]
		UDP_PEER_INFO = 106,// Front → 앱 : [u64 token][u8 peerRole][u32 extIp4][u16 extPort][u32 localIp4][u16 localPort] (홀펀칭용 상대 주소 교환)
	};

	// HUB 의 UDP_RELAY_ALLOW 수신 시 (HubProcess)
	void Allow(uint64_t token);
}

/**
 * @brief Front 서버의 UDP 패킷 처리 (카메라 영상 UDP 중계).
 */
class IUdpProcess : public GSNetwork::IPlayerProcess::IPlayerProcess
{
public:
	IUdpProcess(void);
	~IUdpProcess(void);

	// UDP 전용 프로세서라 TCP 처리는 없음
	VOID Process(boost::shared_ptr<XDATA> pBuffer,boost::shared_ptr<GSClient> pClient) {}

	/**
	 * @brief UDP 패킷을 MainId(FrontUdpRelay::UDP_*)에 따라 처리합니다.
	 * @param pClient 패킷을 받은 UDP 포트 객체 (응답/중계도 이 포트로 보내야 상대 공유기를 통과한다)
	 */
	VOID Process2(boost::shared_ptr<XDATA> pBuffer, boost::shared_ptr<GSClient> pClient, string remoteaddress, int remoteport);

protected:

	DECLARE_MSG_MAP(IUdpProcess)
};

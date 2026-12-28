/**
 *  파일 : NETPROTOCOL/packet.c
 *
 *  전체 기능 : 이더넷 묶음 보내기와 받기, 네트워크 전체를 시작하는 곳
 *    받는 흐름: 랜카드 인터럽트 → netdev_rx_add_queue()가 줄에 넣음 → task_net_packet()이 꺼냄 → net_packet_handler() → IP → TCP 또는 UDP
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/arp.c, NETPROTOCOL/ip.c, NETPROTOCOL/ipv6.c, NETPROTOCOL/tcp.c, Main.c
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "../Task.h"
#include "../Synchronization.h"
#include "../DynamicMemory.h"

extern netif_t netif_list;
extern unsigned long timer_ticks;
extern void net_proto_tcp_flush_acks (void);
extern void net_proto_tcp_timer (void);
extern int net_proto_tcp_loopback (void);

static SPINLOCK g_tx_pkt_lock;
static int g_tx_pkt_lock_init = 0;

/**
 *  잠금을 아직 만들지 않았으면 만들기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → packet_ensure_lock()
 *  호출하는 곳 : net_packet_send(), net_packet_send2(), init_packet()
 *  호출하는 함수 : InitializeSpinLock()
 */
static void packet_ensure_lock (void)
{
	if (!g_tx_pkt_lock_init) {
		InitializeSpinLock (&g_tx_pkt_lock);
		g_tx_pkt_lock_init = 1;
	}
}

/**
 *  이더넷 머리를 붙여 보내기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           buf (char*) - 머리 뒤에 붙일 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 보냄, 0 실패
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → ndp_send_rrequest() → net_proto_ipv6_send() → net_packet_send()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → ndp_send_rrequest() → net_proto_ipv6_send() → net_packet_send()
 *  호출하는 곳 : arp_send_request(), arp_send_reply(), net_proto_ip_send(), net_proto_ipv6_send()
 *  호출하는 함수 : printf(), packet_ensure_lock(), LockForSpinLock(), memcpy(), UnlockForSpinLock()
 */
unsigned net_packet_send (netif_t *netif, packet_t *packet, char *buf, unsigned len)
{
	if (!netif || !packet || !buf || !netif->dev || !netif->dev->write) {
		printf ("net_packet_send failed\n");
		return 0;
	}

	if (14 + len > sizeof (netif->buf_tx))
		return 0;

	packet_ensure_lock ();
	LockForSpinLock (&g_tx_pkt_lock);

	memcpy (netif->buf_tx, (char *) packet, 14);
	memcpy (netif->buf_tx + 14, buf, len);

	unsigned ret = netif->dev->write ((char *) netif->buf_tx, 14 + len);
	if (ret)
		netif->dev->info_tx += 14 + len;

	UnlockForSpinLock (&g_tx_pkt_lock);
	return ret ? 1 : 0;
}

/**
 *  머리까지 다 만들어진 묶음 보내기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           buf (char*) - 이더넷 머리부터 시작하는 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 보낸 바이트 수, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → … → net_proto_tcp_loopback() → HandleIPPacket() → tcp_send_reset() → frame_send() → net_packet_send2()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → tcp_send_segment() → tcp_output() → frame_send() → net_packet_send2()
 *  호출하는 곳 : frame_send()
 *  호출하는 함수 : printf(), packet_ensure_lock(), LockForSpinLock(), memcpy(), UnlockForSpinLock()
 */
unsigned net_packet_send2 (netif_t *netif, char *buf, unsigned len)
{
	if (!netif || !buf || !netif->dev || !netif->dev->write) {
		printf ("net_packet_send2 failed\n");
		return 0;
	}

	if (len == 0 || len > sizeof (netif->buf_tx))
		return 0;

	packet_ensure_lock ();
	LockForSpinLock (&g_tx_pkt_lock);

	memcpy (netif->buf_tx, buf, len);
	unsigned ret = netif->dev->write ((char *) netif->buf_tx, len);
	if (ret)
		netif->dev->info_tx += len;

	UnlockForSpinLock (&g_tx_pkt_lock);
	return ret ? len : 0;
}

/**
 *  받은 묶음을 종류(IPv4, ARP, IPv6)에 따라 넘기기
 *
 *  기능   : Dispatch received Ethernet frame
 *  입력   : buf (char*) - 이더넷 머리부터 시작하는 묶음
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler()
 *  호출하는 곳 : task_net_packet()
 *  호출하는 함수 : net_proto_ip_handler(), net_proto_arp_handler(), net_proto_ipv6_handler()
 */
unsigned net_packet_handler (char *buf, unsigned len)
{
	if (!buf || len < sizeof (packet_t))
		return 0;

	packet_t *packet = (packet_t *) buf;
	unsigned payload_len = len - sizeof (packet_t);
	char *payload = buf + sizeof (packet_t);

	switch (packet->type) {
		case NET_PACKET_TYPE_IPV4:
			return net_proto_ip_handler (packet, payload, payload_len);
		case NET_PACKET_TYPE_ARP:
			return net_proto_arp_handler (packet, payload, payload_len);
		case NET_PACKET_TYPE_IPV6:
			return net_proto_ipv6_handler (packet, payload, payload_len);
	}

	return 1;
}

/**
 *  네트워크 태스크 (끝나지 않는다)
 *
 *  기능   : Background task polling received frames from NIC ring (batch-drained for high throughput)
 *           모든 랜카드에서 받은 묶음을 처리하고, 밀린 확인 응답을 보내고, TCP의 시간을 확인한다. 할 일이 없으면 잠깐 쉰다
 *  입력   : 없음
 *  반환   : unsigned - 1 (실제로는 돌아오지 않는다)
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet()
 *  호출하는 곳 : init_packet()(주소를 넘김)
 *  호출하는 함수 : netdev_rx(), net_packet_handler(), net_proto_tcp_loopback(), net_proto_tcp_timer(), net_proto_tcp_flush_acks(), Schedule(), Sleep()
 */
unsigned task_net_packet ()
{
	netif_t *netif;

	while (1) {
		int processed = 0;
		for (int burst = 0; burst < 32; burst++) {
			BOOL gotAny = FALSE;
			for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
				if (netif != 0 && netif->dev != 0) {
					int ret = netdev_rx (netif->dev, netif->buf_rx, 2048);
					if (ret > 0) {
						gotAny = TRUE;
						processed++;
						net_packet_handler (netif->buf_rx, (unsigned) ret);
					}
				}
			}
			if (!gotAny)
				break;
		}

		processed += net_proto_tcp_loopback ();
		net_proto_tcp_timer ();

		/* Flush any coalesced TCP ACKs immediately at end of RX burst (0ms delay) */
		if (processed > 0) {
			net_proto_tcp_flush_acks ();
			Schedule ();
		} else {
			Sleep (1);
		}
	}

	return 1;
}

/**
 *  네트워크의 모든 부분을 준비하고 네트워크 태스크 만들기
 *
 *  입력   : 없음
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet()
 *  호출하는 곳 : InitNetwork()
 *  호출하는 함수 : packet_ensure_lock(), init_net_proto_unix(), printf(), init_hostname(), init_net_proto_tcp(), init_net_proto_tcp6(), init_net_proto_udp(), init_net_proto_udp6(), init_net_proto_dns(), init_net_proto_tun6() 외 2개
 */
unsigned init_packet ()
{
	packet_ensure_lock ();

	if (!init_net_proto_unix ()) {
		printf ("init_net_proto_unix Fail\n");
		return 0;
	}

	if (!init_hostname ()) {
		printf ("init_hostname Fail\n");
		return 0;
	}

	if (!init_net_proto_tcp ()) {
		printf ("init_net_proto_tcp Fail\n");
		return 0;
	}

	if (!init_net_proto_tcp6 ()) {
		printf ("init_net_proto_tcp6 Fail\n");
		return 0;
	}

	if (!init_net_proto_udp ()) {
		printf ("init_net_proto_udp Fail\n");
		return 0;
	}

	if (!init_net_proto_udp6 ()) {
		printf ("init_net_proto_udp6 Fail\n");
		return 0;
	}

	if (!init_net_proto_dns ()) {
		printf ("init_net_proto_dns Fail\n");
		return 0;
	}

	if (!init_net_proto_tun6 ()) {
		printf ("init_net_proto_tun6 Fail\n");
		return 0;
	}

	// [비트] TASK_FLAGS_THREAD, TASK_FLAGS_HIGH 표시를 함께 쓴다
	TCB *task_netcore = CreateTask (TASK_FLAGS_THREAD | TASK_FLAGS_HIGH, 0, 0,
		(QWORD) task_net_packet, TASK_LOADBALANCINGID);

	if (!task_netcore)
		return 0;

	return 1;
}

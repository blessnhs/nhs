/**
 *  파일 : NETPROTOCOL/if.c
 *
 *  전체 기능 : 네트워크 장치(netif)의 목록과 설정: IP 주소, 서브넷 마스크, 게이트웨이, 기본으로 쓸 장치
 *
 *  이 파일을 쓰는 곳 : NetworkSettings.c, NETPROTOCOL/udp6.c, NETPROTOCOL/udp.c, ConsoleShell.c, NETPROTOCOL/dhcp.c, DriverKernel.c, NETPROTOCOL/ndp.c, NETPROTOCOL/tcp6.c, WIN32/Win32API.c, Main.c 외 11곳
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "ip.h"
#include "arp.h"
#include "ndp.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"

netif_t netif_list;
static net_port netif_port = 49152;
extern unsigned short _rand14 (void);
static netif_t *g_default_netif = 0;

/**
 *  이름(eth0 등)으로 장치 찾기
 *
 *  기능   : Find interface by device name (e.g. "eth0")
 *  입력   : name (char*) - 이름
 *  반환   : netif_t* - 장치, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → netif_findbyname()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netif_findbyname()
 *  호출하는 곳 : netif_get_default(), SVR(), Ping(), NetTest(), dk_JgNetRegisterAdapter(), BootNetworkDhcpTask(), net_proto_icmp6_handler(), net_proto_ipv6_network() 외 19곳
 *  호출하는 함수 : strcmp()
 */
netif_t *netif_findbyname (char *name)
{
	if (!name)
		return 0;

	netif_t *netif;
	for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
		if (netif->dev && netif->dev->name && !strcmp (netif->dev->name, name))
			return netif;
	}

	return 0;
}

/**
 *  기본으로 쓸 장치 정하기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → netif_set_default()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → netif_set_default()
 *  호출하는 곳 : dhcp_config_if()
 */
void netif_set_default (netif_t *netif)
{
	if (netif && netif->dev)
		g_default_netif = netif;
}

/**
 *  기본으로 쓸 장치 얻기
 *
 *  기능   : 정해 둔 장치 → 주소를 받은 장치 → 목록의 첫 장치 차례로 고른다
 *  입력   : 없음
 *  반환   : netif_t* - 장치, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_gethostbyname() → netif_get_default()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp_connect() → netif_get_default()
 *  호출하는 곳 : arp_cache_get(), net_proto_icmp_handler(), net_proto_ip_network(), net_proto_tcp_connect(), net_proto_udp_connect(), net_proto_udp_send(), net_proto_udp_sendto(), net_proto_udp_bind() 외 3곳
 *  호출하는 함수 : netif_findbyname()
 */
netif_t *netif_get_default (void)
{
	netif_t *netif;
	if (g_default_netif && g_default_netif->dev) {
		for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
			if (netif == g_default_netif)
				return g_default_netif;
		}
	}

	/* Prefer any active DHCP-configured interface (e.g. wlan0) over static fallback */
	for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
		if (netif->dev && netif->cfg == IF_CFG_TYPE_DHCP && netif->ip != 0)
			return netif;
	}

	netif = netif_findbyname ("eth0");
	if (netif)
		return netif;

	if (netif_list.next != &netif_list)
		return netif_list.next;

	return 0;
}

/**
 *  IPv4 주소 정하기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           ip (net_ipv4) - IP 주소
 *           cfg (unsigned char) - 주소를 정한 방법 (직접 정함, DHCP)
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → netif_ip_addr()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → netif_ip_addr()
 *  호출하는 곳 : netif_create(), dhcp_config_if(), ns_apply_and_connect()
 */
unsigned netif_ip_addr (netif_t *netif, net_ipv4 ip, unsigned char cfg)
{
	if (!netif)
		return 0;

	netif->ip = ip;
	netif->cfg = cfg;
	return 1;
}

/**
 *  서브넷 마스크 정하기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           mask (net_ipv4) - 서브넷 마스크
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → netif_mask_addr()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → netif_mask_addr()
 *  호출하는 곳 : netif_create(), dhcp_config_if(), ns_apply_and_connect()
 */
unsigned netif_mask_addr (netif_t *netif, net_ipv4 mask)
{
	if (!netif)
		return 0;

	netif->netmask = mask;
	return 1;
}

/**
 *  전체에서 쓰는 IPv6 주소 정하기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           ip (net_ipv6) - IP 주소
 *           cfg (unsigned char) - 주소를 정한 방법 (직접 정함, DHCP)
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create() → netif_create() → netif_ipv6_addr()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netdev_create() → netif_create() → netif_ipv6_addr()
 *  호출하는 곳 : netif_create(), ndp_radvert_handler(), ns_apply_and_connect()
 *  호출하는 함수 : memcpy()
 */
unsigned netif_ipv6_addr (netif_t *netif, net_ipv6 ip, unsigned char cfg)
{
	if (!netif)
		return 0;

	memcpy (netif->ipv6, ip, sizeof (net_ipv6));
	netif->cfgv6 = cfg;
	return 1;
}

/**
 *  같은 선 안에서만 쓰는 IPv6 주소(fe80::) 정하기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           ip (net_ipv6) - IP 주소
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create() → netif_create() → netif_ipv6_ll_addr()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netdev_create() → netif_create() → netif_ipv6_ll_addr()
 *  호출하는 곳 : netif_create()
 *  호출하는 함수 : memcpy()
 */
unsigned netif_ipv6_ll_addr (netif_t *netif, net_ipv6 ip)
{
	if (!netif)
		return 0;

	memcpy (netif->ipv6_ll, ip, sizeof (net_ipv6));
	return 1;
}

/**
 *  IPv4 게이트웨이 정하기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           gw (net_ipv4) - 게이트웨이(공유기)의 주소
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → netif_gw_addr()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → netif_gw_addr()
 *  호출하는 곳 : netif_create(), dhcp_config_if(), ns_apply_and_connect()
 */
unsigned netif_gw_addr (netif_t *netif, net_ipv4 gw)
{
	if (!netif)
		return 0;

	netif->gw = gw;
	return 1;
}

/**
 *  IPv6 게이트웨이 정하기
 *
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           gw (net_ipv6) - 게이트웨이(공유기)의 주소
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create() → netif_create() → netif_gwv6_addr()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netdev_create() → netif_create() → netif_gwv6_addr()
 *  호출하는 곳 : netif_create(), ndp_radvert_handler(), ns_apply_and_connect()
 *  호출하는 함수 : memcpy()
 */
unsigned netif_gwv6_addr (netif_t *netif, net_ipv6 gw)
{
	if (!netif)
		return 0;

	memcpy (netif->gwv6, gw, sizeof (net_ipv6));
	return 1;
}

/**
 *  하드웨어 주소로 IPv6 주소의 뒤쪽 절반 만들기
 *
 *  기능   : Generate IEEE EUI-64 interface identifier from 6-byte MAC address
 *  입력   : mac (const mac_addr_t) - 하드웨어 주소
 *           prefix0 (unsigned short) - 앞부분 첫째 자리
 *           prefix1 (unsigned short) - 앞부분 둘째 자리
 *           prefix2 (unsigned short) - 앞부분 셋째 자리
 *           prefix3 (unsigned short) - 앞부분 넷째 자리
 *  출력   : out (net_ipv6) - IPv6 주소
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create() → netif_create() → netif_make_eui64()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netdev_create() → netif_create() → netif_make_eui64()
 *  호출하는 곳 : netif_create()
 *  호출하는 함수 : NET_IPV6_TO_ADDR()
 */
static void netif_make_eui64 (const mac_addr_t mac, unsigned short prefix0,
	unsigned short prefix1, unsigned short prefix2, unsigned short prefix3, net_ipv6 out)
{
	// [비트] 첫 바이트의 비트 1을 뒤집고, 가운데에 FF FE를 넣는다
	unsigned short id4 = (unsigned short) ((((unsigned short) (mac[0] ^ 0x02)) << 8) | mac[1]);
	unsigned short id5 = (unsigned short) ((((unsigned short) mac[2]) << 8) | 0xff);
	unsigned short id6 = (unsigned short) ((0xfe << 8) | mac[3]);
	unsigned short id7 = (unsigned short) ((((unsigned short) mac[4]) << 8) | mac[5]);

	NET_IPV6_TO_ADDR (out, prefix0, prefix1, prefix2, prefix3, id4, id5, id6, id7);
}

/**
 *  새 네트워크 장치를 만들어 처음 주소를 넣고 목록에 더하기
 *
 *  기능   : Create new network interface
 *  입력   : dev (struct netdev_t*) - 랜카드 드라이버의 정보
 *  반환   : netif_t* - 장치, 실패하면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create() → netif_create()
 *           또는 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netdev_create() → netif_create()
 *  호출하는 곳 : netdev_create()
 *  호출하는 함수 : AllocateMemory(), memset(), netif_ip_addr(), netif_mask_addr(), netif_gw_addr(), netif_make_eui64(), netif_ipv6_ll_addr(), NET_IPV6_TO_ADDR(), netif_ipv6_addr(), netif_gwv6_addr(), netif_attach()
 */
netif_t *netif_create (struct netdev_t *dev)
{
	if (!dev)
		return 0;

	netif_t *netif = (netif_t *) NEW (sizeof (netif_t));
	if (!netif)
		return 0;

	memset (netif, 0, sizeof (netif_t));
	netif->dev = dev;

	/* Default IPv4 configuration (updated via DHCP if available) */
	netif_ip_addr (netif, NET_IPV4_TO_ADDR (192, 168, 0, 25), IF_CFG_TYPE_STATIC);
	netif_mask_addr (netif, NET_IPV4_TO_ADDR (255, 255, 255, 0));
	netif_gw_addr (netif, NET_IPV4_TO_ADDR (192, 168, 0, 1));

	/* Auto-generate EUI-64 Link-Local IPv6 (fe80::...) from MAC */
	net_ipv6 ll;
	netif_make_eui64 (dev->dev_addr, 0xfe80, 0, 0, 0, ll);
	netif_ipv6_ll_addr (netif, ll);

	/* Default SLAAC-compatible IPv6 fallback (updated automatically by Router Advertisement) */
	net_ipv6 ipv6_def, gwv6_def;
	netif_make_eui64 (dev->dev_addr, 0xfec0, 0, 0, 0, ipv6_def);
	NET_IPV6_TO_ADDR (gwv6_def, 0xfec0, 0, 0, 0, 0, 0, 0, 0x0002);
	netif_ipv6_addr (netif, ipv6_def, IF_CFG_TYPE_STATIC);
	netif_gwv6_addr (netif, gwv6_def);

	netif_attach (netif);
	return netif;
}

/**
 *  장치를 목록에 넣기
 *
 *  기능   : Add into interface list
 *  입력   : netif (netif_t*) - 네트워크 장치
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgNetRegisterAdapter() → netif_attach()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create() → netif_create() → netif_attach()
 *  호출하는 곳 : netif_create(), dk_JgNetRegisterAdapter()
 */
void netif_attach (netif_t *netif)
{
	netif->next = &netif_list;
	netif->prev = netif_list.prev;
	netif->prev->next = netif;
	netif->next->prev = netif;
}

/**
 *  뽑힌 장치를 목록에서 빼기
 *
 *  기능   : Take an unplugged interface out of the list. Connections and running loops may still point to
 *           it, so it is not freed and keeps its own next pointer.
 *           연결이나 돌고 있는 반복이 아직 가리킬 수 있어 메모리는 돌려주지 않는다
 *  입력   : netif (netif_t*) - 네트워크 장치
 *  반환   : 없음
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgNetUnregisterAdapter() → netif_detach()
 *  호출하는 곳 : dk_JgNetUnregisterAdapter()
 */
void netif_detach (netif_t *netif)
{
	netif->prev->next = netif->next;
	netif->next->prev = netif->prev;
}

/**
 *  한 바이트를 16진수 두 자리로 찍기
 *
 *  입력   : v (unsigned char) - 값
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] IfConfig() → iflist_display() → print_hex2()
 *  호출하는 곳 : iflist_display()
 *  호출하는 함수 : printf()
 */
static void print_hex2 (unsigned char v)
{
	static const char hex[] = "0123456789abcdef";
	char buf[3];
	// [비트] 위 4비트와 아래 4비트를 글자 하나씩으로 바꾼다
	buf[0] = hex[(v >> 4) & 0xf];
	buf[1] = hex[v & 0xf];
	buf[2] = '\0';
	printf ("%s", buf);
}

/**
 *  모든 네트워크 장치의 주소와 상태를 콘솔에 찍기 (명령 "ifconfig")
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] IfConfig() → iflist_display()
 *  호출하는 곳 : IfConfig()
 *  호출하는 함수 : printf(), print_hex2(), net_proto_ip_convert2(), net_proto_ipv6_format()
 */
void iflist_display ()
{
	netif_t *netif;
	char ipv4_str[20];
	char mask_str[20];
	char gw4_str[20];
	char ipv6_str[48];
	char ipv6ll_str[48];
	char gw6_str[48];

	for (netif = netif_list.next; netif != &netif_list; netif = netif->next) {
		if (!netif->dev)
			continue;

		printf ("%s\tLink encap: Ethernet  HWaddr ", netif->dev->name);
		for (int m = 0; m < 6; m++) {
			print_hex2 (netif->dev->dev_addr[m]);
			if (m < 5)
				printf (":");
		}
		printf ("\n");

		net_proto_ip_convert2 (netif->ip, ipv4_str);
		net_proto_ip_convert2 (netif->netmask, mask_str);
		net_proto_ip_convert2 (netif->gw, gw4_str);
		printf ("\tinet addr: %s  Mask: %s  GW: %s (%s)\n",
			ipv4_str, mask_str, gw4_str,
			netif->cfg == IF_CFG_TYPE_DHCP ? "DHCP" : "Static");

		net_proto_ipv6_format (netif->ipv6, ipv6_str, sizeof (ipv6_str));
		net_proto_ipv6_format (netif->ipv6_ll, ipv6ll_str, sizeof (ipv6ll_str));
		net_proto_ipv6_format (netif->gwv6, gw6_str, sizeof (gw6_str));
		printf ("\tinet6 addr: %s/64 (%s)\n",
			ipv6_str, netif->cfgv6 == IF_CFG_TYPE_RADVERT ? "SLAAC" : "Static");
		printf ("\tinet6 link: %s/64  GW6: %s\n", ipv6ll_str, gw6_str);

		printf ("\tRX bytes: %d  TX bytes: %d\n\n",
			(int) netif->dev->info_rx, (int) netif->dev->info_tx);
	}
}

/**
 *  앱이 정하지 않았을 때 쓸 우리 쪽 포트 고르기
 *
 *  기능   : Ephemeral port allocator (IANA dynamic range 49152..65534)
 *  입력   : 없음
 *  반환   : net_port - 49152~65534 사이의 포트
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp_connect() → netif_port_get()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_tcp_connect() → netif_port_get()
 *  호출하는 곳 : net_proto_tcp_connect(), net_proto_tcp6_conn_estabilish(), net_proto_udp_connect(), net_proto_udp_send(), net_proto_udp_sendto(), net_proto_udp6_connect(), net_proto_udp6_send(), net_proto_udp6_sendto()
 */
net_port netif_port_get ()
{
	netif_port++;
	if (netif_port < 49152 || netif_port >= 65535)
		netif_port = 49152;

	return netif_port;
}

/**
 *  장치 목록 준비 (ARP와 NDP도 함께)
 *
 *  입력   : 없음
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_netif()
 *  호출하는 곳 : InitNetwork()
 *  호출하는 함수 : _rand14(), init_proto_arp(), init_proto_ndp()
 */
unsigned init_netif ()
{
	netif_list.next = &netif_list;
	netif_list.prev = &netif_list;

	/* Starting at the same port after every boot collides with connections that servers still
	 * remember from before the reboot */
	netif_port = (net_port) (49152 + _rand14 ());

	if (!init_proto_arp ())
		return 0;

	if (!init_proto_ndp ())
		return 0;

	return 1;
}

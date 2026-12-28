/**
 *  파일 : NETPROTOCOL/ipv6.c
 *
 *  전체 기능 : IPv6: 주소 다루기(비교, 글자로 바꾸기, 종류 구별)와 묶음 보내기, 받기
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/ndp.c, NETPROTOCOL/udp6.c, NETPROTOCOL/tcp6.c, NETPROTOCOL/socket.c, NETPROTOCOL/icmp6.c, NetworkSettings.c, ConsoleShell.c, NETPROTOCOL/if.c, NETPROTOCOL/packet.c
 */
#include "eth.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "ip.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Console.h"

/**
 *  16비트 수 여덟 개로 IPv6 주소 만들기
 *
 *  입력   : a (unsigned short) - 첫째 자리
 *           b (unsigned short) - 둘째 자리
 *           c (unsigned short) - 셋째 자리
 *           d (unsigned short) - 넷째 자리
 *           e (unsigned short) - 다섯째 자리
 *           f (unsigned short) - 여섯째 자리
 *           g (unsigned short) - 일곱째 자리
 *           h (unsigned short) - 여덟째 자리
 *  출력   : ip (net_ipv6) - 주소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → ndp_send_rrequest() → NET_IPV6_TO_ADDR()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetTapRegister() → netdev_create() → netif_create() → NET_IPV6_TO_ADDR()
 *  호출하는 곳 : netif_make_eui64(), netif_create(), ndp_send_rrequest(), ndp_send_nbrequest(), ndp_send_nbreply()
 */
void NET_IPV6_TO_ADDR (net_ipv6 ip, unsigned short a, unsigned short b, unsigned short c, unsigned short d,
	unsigned short e, unsigned short f, unsigned short g, unsigned short h)
{
	ip[0] = swap16 (a);
	ip[1] = swap16 (b);
	ip[2] = swap16 (c);
	ip[3] = swap16 (d);
	ip[4] = swap16 (e);
	ip[5] = swap16 (f);
	ip[6] = swap16 (g);
	ip[7] = swap16 (h);
}

/**
 *  주소 두 개가 같은가
 *
 *  입력   : ip (net_ipv6) - IPv6 주소
 *           ip2 (net_ipv6) - 다른 주소
 *  반환   : unsigned - 같으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_write() → ndp_cache_get() → net_proto_ipv6_cmp()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping() → net_proto_icmp6_send() → ndp_cache_get() → net_proto_ipv6_cmp()
 *  호출하는 곳 : net_proto_ipv6_is_local_addr(), ndp_cache_add(), ndp_cache_get(), net_proto_tcp6_conn_check(), net_proto_udp6_conn_check()
 */
unsigned net_proto_ipv6_cmp (net_ipv6 ip, net_ipv6 ip2)
{
	for (unsigned i = 0; i < 8; i++) {
		if (ip[i] != ip2[i])
			return 0;
	}
	return 1;
}

/**
 *  빈 주소(::)인가
 *
 *  입력   : ip (const net_ipv6) - IPv6 주소
 *  반환   : unsigned - 맞으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind() → net_proto_tcp6_bind() → net_proto_ipv6_is_unspecified()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind() → net_proto_tcp6_bind() → net_proto_ipv6_is_unspecified()
 *  호출하는 곳 : net_proto_ipv6_select_src(), net_proto_ipv6_network(), net_proto_icmp6_handler(), ndp_send_nbrequest(), ndp_send_nbreply(), ndp_nbsol_handler(), ndp_nbadvert_handler(), ndp_radvert_handler() 외 10곳
 */
unsigned net_proto_ipv6_is_unspecified (const net_ipv6 ip)
{
	for (unsigned i = 0; i < 8; i++) {
		if (ip[i] != 0)
			return 0;
	}
	return 1;
}

/**
 *  같은 선 안에서만 쓰는 주소(fe80::)인가
 *
 *  입력   : ip (const net_ipv6) - IPv6 주소
 *  반환   : unsigned - 맞으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sendto() → sendto() → net_proto_udp6_sendto() → net_proto_ipv6_select_src() → net_proto_ipv6_is_linklocal()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping() → net_proto_icmp6_send() → net_proto_ipv6_select_src() → net_proto_ipv6_is_linklocal()
 *  호출하는 곳 : net_proto_ipv6_select_src(), net_proto_ipv6_network()
 */
unsigned net_proto_ipv6_is_linklocal (const net_ipv6 ip)
{
	unsigned short w0 = swap16 (ip[0]);
	// [비트] 앞 10비트가 1111111010인지 본다
	return ((w0 & 0xffc0) == 0xfe80) ? 1 : 0;
}

/**
 *  여러 명에게 보내는 주소(ff00::)인가
 *
 *  입력   : ip (const net_ipv6) - IPv6 주소
 *  반환   : unsigned - 맞으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sendto() → sendto() → net_proto_udp6_sendto() → net_proto_ipv6_select_src() → net_proto_ipv6_is_multicast()
 *           또는 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler() → net_proto_ipv6_is_multicast()
 *  호출하는 곳 : net_proto_ipv6_select_src(), net_proto_ipv6_network(), net_proto_icmp6_handler(), ndp_send_nbrequest(), ndp_cache_get()
 */
unsigned net_proto_ipv6_is_multicast (const net_ipv6 ip)
{
	unsigned short w0 = swap16 (ip[0]);
	// [비트] 앞 8비트가 모두 1인지 본다
	return ((w0 & 0xff00) == 0xff00) ? 1 : 0;
}

/**
 *  IPv4 주소를 담은 IPv6 주소(::ffff:a.b.c.d)인가
 *
 *  기능   : Check if IPv6 address is IPv4-mapped (::ffff:a.b.c.d)
 *  입력   : ip (const net_ipv6) - IPv6 주소
 *  출력   : out_v4 (net_ipv4*) - IPv4 주소, NULL이면 받지 않는다
 *  반환   : unsigned - 맞으면 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_ipv6_is_v4mapped()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_ipv6_is_v4mapped()
 *  호출하는 곳 : net_proto_ipv6_format(), Ping(), connect(), sendto(), bind()
 */
unsigned net_proto_ipv6_is_v4mapped (const net_ipv6 ip, net_ipv4 *out_v4)
{
	if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0 &&
		ip[4] == 0 && ip[5] == 0xffff) {
		if (out_v4) {
			unsigned char *b = (unsigned char *) &ip[6];
			*out_v4 = NET_IPV4_TO_ADDR (b[0], b[1], b[2], b[3]);
		}
		return 1;
	}
	return 0;
}

/**
 *  IPv4 주소를 IPv6 모양(::ffff:a.b.c.d)으로 만들기
 *
 *  기능   : Construct IPv4-mapped IPv6 address ::ffff:a.b.c.d
 *  입력   : v4 (net_ipv4) - IPv4 주소
 *  출력   : out_v6 (net_ipv6) - IPv6 주소
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recvfrom() → recvfrom() → net_proto_ipv6_make_v4mapped()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest() → recvfrom() → net_proto_ipv6_make_v4mapped()
 *  호출하는 곳 : recvfrom()
 *  호출하는 함수 : memset(), memcpy()
 */
void net_proto_ipv6_make_v4mapped (net_ipv4 v4, net_ipv6 out_v6)
{
	memset (out_v6, 0, sizeof (net_ipv6));
	out_v6[5] = 0xffff;
	memcpy (&out_v6[6], &v4, 4);
}

/**
 *  이 랜카드의 주소인가
 *
 *  기능   : Check whether an IPv6 address matches any local address on netif (global or link-local)
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           ip (const net_ipv6) - IPv6 주소
 *  반환   : unsigned - 맞으면 1
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler() → net_proto_ipv6_is_local_addr()
 *  호출하는 곳 : net_proto_icmp6_handler(), ndp_nbsol_handler(), net_proto_tcp6_conn_check(), net_proto_udp6_conn_check()
 *  호출하는 함수 : net_proto_ipv6_cmp()
 */
unsigned net_proto_ipv6_is_local_addr (netif_t *netif, const net_ipv6 ip)
{
	if (!netif)
		return 0;
	if (net_proto_ipv6_cmp (netif->ipv6, (unsigned short *) ip))
		return 1;
	if (net_proto_ipv6_cmp (netif->ipv6_ll, (unsigned short *) ip))
		return 1;
	return 0;
}

/**
 *  받는 쪽에 맞는 우리 주소 고르기
 *
 *  기능   : Choose appropriate source IPv6 address for a given destination (RFC 6724 scope matching)
 *           같은 선 안의 주소로 보낼 때는 fe80:: 주소를, 바깥으로 보낼 때는 전체에서 쓰는 주소를 쓴다
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           dest (const net_ipv6) - 받는 쪽 주소
 *  출력   : src_out (net_ipv6) - 우리 주소
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_sendto() → sendto() → net_proto_udp6_sendto() → net_proto_ipv6_select_src()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_icmp6_ping() → net_proto_icmp6_send() → net_proto_ipv6_select_src()
 *  호출하는 곳 : net_proto_icmp6_send(), ndp_send_nbrequest(), net_proto_tcp6_write(), net_proto_tcp6_conn_set(), net_proto_udp6_sendto(), net_proto_udp6_write(), net_proto_udp6_conn_set()
 *  호출하는 함수 : memset(), net_proto_ipv6_is_linklocal(), net_proto_ipv6_is_multicast(), net_proto_ipv6_is_unspecified(), memcpy()
 */
void net_proto_ipv6_select_src (netif_t *netif, const net_ipv6 dest, net_ipv6 src_out)
{
	if (!netif) {
		memset (src_out, 0, sizeof (net_ipv6));
		return;
	}

	if (net_proto_ipv6_is_linklocal (dest) ||
		// [비트] 아래 4비트 = 여러 명 주소가 미치는 범위 (2 이하면 같은 선 안)
		(net_proto_ipv6_is_multicast (dest) && (swap16 (dest[0]) & 0x000f) <= 2) ||
		net_proto_ipv6_is_unspecified (netif->ipv6)) {
		memcpy (src_out, netif->ipv6_ll, sizeof (net_ipv6));
	} else {
		memcpy (src_out, netif->ipv6, sizeof (net_ipv6));
	}
}

/**
 *  주소를 짧은 글자로 바꾸기 (0이 이어진 가장 긴 부분을 ::로 줄인다)
 *
 *  기능   : Format IPv6 address in RFC 5952 compressed form (supports ::ffff:a.b.c.d)
 *  입력   : ip (const net_ipv6) - IPv6 주소
 *           outlen (int) - out의 크기
 *  출력   : out (char*) - 글자
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_ipv6_format()
 *  호출하는 곳 : net_proto_ipv6_print(), Ping(), iflist_display(), inet_ntop(), ns_load_from_netif(), ns_draw(), ns_apply_and_connect()
 *  호출하는 함수 : net_proto_ipv6_is_v4mapped(), net_proto_ip_convert2(), sprintf()
 */
unsigned net_proto_ipv6_format (const net_ipv6 ip, char *out, int outlen)
{
	if (!out || outlen < 4)
		return 0;

	net_ipv4 v4 = 0;
	if (net_proto_ipv6_is_v4mapped (ip, &v4)) {
		char v4str[20];
		net_proto_ip_convert2 (v4, v4str);
		sprintf (out, "::ffff:%s", v4str);
		return 1;
	}

	unsigned short words[8];
	for (int i = 0; i < 8; i++)
		words[i] = swap16 (ip[i]);

	/* Find longest run of zeros (length >= 2) */
	int best_start = -1, best_len = 0;
	int cur_start = -1, cur_len = 0;
	for (int i = 0; i < 8; i++) {
		if (words[i] == 0) {
			if (cur_start == -1) {
				cur_start = i;
				cur_len = 1;
			} else {
				cur_len++;
			}
			if (cur_len > best_len) {
				best_start = cur_start;
				best_len = cur_len;
			}
		} else {
			cur_start = -1;
			cur_len = 0;
		}
	}
	if (best_len < 2) {
		best_start = -1;
		best_len = 0;
	}

	static const char hex[] = "0123456789abcdef";
	int pos = 0;

	for (int i = 0; i < 8; ) {
		if (i == best_start) {
			if (pos + 2 >= outlen)
				break;
			out[pos++] = ':';
			out[pos++] = ':';
			i += best_len;
			continue;
		}
		if (i > 0 && !(best_start != -1 && i == best_start + best_len)) {
			if (pos + 1 >= outlen)
				break;
			out[pos++] = ':';
		}

		unsigned short w = words[i];
		char tmp[5];
		int tlen = 0;
		if (w == 0) {
			tmp[tlen++] = '0';
		} else {
			int started = 0;
			for (int shift = 12; shift >= 0; shift -= 4) {
				// [비트] 16비트 값을 4비트씩 꺼내 16진수 글자로 만든다
				unsigned nibble = (w >> shift) & 0xf;
				if (nibble || started || shift == 0) {
					tmp[tlen++] = hex[nibble];
					started = 1;
				}
			}
		}
		for (int k = 0; k < tlen && pos + 1 < outlen; k++)
			out[pos++] = tmp[k];
		i++;
	}

	out[pos] = '\0';
	return 1;
}

/**
 *  주소를 콘솔에 찍기
 *
 *  입력   : ip (net_ipv6) - IPv6 주소
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : net_proto_ipv6_format(), printf()
 */
void net_proto_ipv6_print (net_ipv6 ip)
{
	char buf[48];
	net_proto_ipv6_format (ip, buf, sizeof (buf));
	printf ("%s", buf);
}

/**
 *  16진수 글자를 수로
 *
 *  입력   : c (char) - 글자
 *  반환   : int - 0~15, 아니면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_inet_addr() → inet_pton() → net_proto_ipv6_convert() → hex_val()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_ipv6_convert() → hex_val()
 *  호출하는 곳 : net_proto_ipv6_convert()
 */
static int hex_val (char c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

/**
 *  글자로 된 IPv6 주소를 수로 바꾸기
 *
 *  기능   : Parse RFC 4291 / RFC 5952 IPv6 string without mutating caller string.
 *           Supports full form, compressed "::" form (::1, fec0::2, fe80::1),
 *           bracketed "[fec0::2]", and IPv4-mapped form (::ffff:10.0.2.2).
 *           줄인 모양(::1), 대괄호([fec0::2]), IPv4를 담은 모양(::ffff:10.0.2.2)도 된다
 *  입력   : ip (char*) - 글자
 *  출력   : dest (net_ipv6) - 주소
 *  반환   : unsigned - 1 성공, 0 잘못된 주소
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_inet_addr() → inet_pton() → net_proto_ipv6_convert()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping() → net_proto_ipv6_convert()
 *  호출하는 곳 : Ping(), NetTest(), inet_pton(), gethostbyname(), ns_apply_and_connect()
 *  호출하는 함수 : memcpy(), net_proto_ip_convert(), strcmp(), hex_val()
 */
unsigned net_proto_ipv6_convert (net_ipv6 dest, char *ip)
{
	if (!dest || !ip)
		return 0;

	const char *p = ip;
	while (*p == ' ' || *p == '\t')
		p++;

	int bracketed = 0;
	if (*p == '[') {
		bracketed = 1;
		p++;
	}

	unsigned short head[8];
	unsigned short tail[8];
	int head_cnt = 0;
	int tail_cnt = 0;
	int seen_double_colon = 0;

	if (p[0] == ':' && p[1] == ':') {
		seen_double_colon = 1;
		p += 2;
	}

	while (*p && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '%') {
		/* Check if remaining token is a trailing dotted IPv4 address (e.g. ::ffff:10.0.2.2) */
		const char *scan = p;
		int has_dot = 0;
		while (*scan && *scan != ':' && *scan != ']' && *scan != ' ' && *scan != '%') {
			if (*scan == '.')
				has_dot = 1;
			scan++;
		}

		if (has_dot) {
			char v4buf[20];
			int vlen = (int) (scan - p);
			if (vlen <= 0 || vlen >= (int) sizeof (v4buf))
				return 0;
			memcpy (v4buf, p, vlen);
			v4buf[vlen] = '\0';

			net_ipv4 v4 = net_proto_ip_convert (v4buf);
			if (v4 == 0 && strcmp (v4buf, "0.0.0.0") != 0)
				return 0;

			unsigned char *b = (unsigned char *) &v4;
			// [비트] IPv4 주소의 바이트를 두 개씩 16비트로 합친다
			unsigned short w0 = (unsigned short) (((unsigned short) b[0] << 8) | b[1]);
			unsigned short w1 = (unsigned short) (((unsigned short) b[2] << 8) | b[3]);

			if (seen_double_colon) {
				if (tail_cnt + 2 > 8)
					return 0;
				tail[tail_cnt++] = w0;
				tail[tail_cnt++] = w1;
			} else {
				if (head_cnt + 2 > 8)
					return 0;
				head[head_cnt++] = w0;
				head[head_cnt++] = w1;
			}
			p = scan;
			break;
		}

		/* Parse 1..4 hex digits */
		unsigned int val = 0;
		int digits = 0;
		while (*p) {
			int hv = hex_val (*p);
			if (hv < 0)
				break;
			// [비트] 16진수 한 자리를 더한다 (4비트 밀고 아래에 넣는다)
			val = (val << 4) | (unsigned int) hv;
			digits++;
			if (digits > 4)
				return 0;
			p++;
		}
		if (digits == 0)
			return 0;

		if (seen_double_colon) {
			if (tail_cnt >= 8)
				return 0;
			tail[tail_cnt++] = (unsigned short) val;
		} else {
			if (head_cnt >= 8)
				return 0;
			head[head_cnt++] = (unsigned short) val;
		}

		if (*p == ':') {
			p++;
			if (*p == ':') {
				if (seen_double_colon)
					return 0; /* Only one "::" allowed */
				seen_double_colon = 1;
				p++;
			} else if (*p == '\0' || *p == ']' || *p == ' ' || *p == '%') {
				return 0; /* Trailing single ':' is invalid */
			}
		} else if (*p != '\0' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != '%') {
			return 0;
		}
	}

	if (bracketed && *p != ']')
		return 0;

	if (!seen_double_colon) {
		if (head_cnt != 8)
			return 0;
		for (int i = 0; i < 8; i++)
			dest[i] = swap16 (head[i]);
	} else {
		if (head_cnt + tail_cnt > 7)
			return 0;
		int zero_cnt = 8 - head_cnt - tail_cnt;
		int idx = 0;
		for (int i = 0; i < head_cnt; i++)
			dest[idx++] = swap16 (head[i]);
		for (int i = 0; i < zero_cnt; i++)
			dest[idx++] = 0;
		for (int i = 0; i < tail_cnt; i++)
			dest[idx++] = swap16 (tail[i]);
	}

	return 1;
}

/**
 *  공유기를 거쳐야 하는 바깥 주소인가
 *
 *  기능   : Determine whether IPv6 destination is off-link (requires default IPv6 router).
 *           Returns 0 if on-link (direct NDP), 1 if off-link (route via netif->gwv6).
 *  입력   : ip (net_ipv6) - IPv6 주소
 *  반환   : unsigned - 1 바깥, 0 같은 선 안
 *  콜스택 : 부트로더 → START → Main() → … → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler() → net_proto_icmp6_handler() → net_proto_ipv6_network()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_tcp6_connect() → net_proto_tcp6_write() → ndp_cache_get() → net_proto_ipv6_network()
 *  호출하는 곳 : net_proto_icmp6_handler(), ndp_send_nbrequest(), ndp_cache_get(), net_proto_tcp6_handler(), net_proto_udp6_handler()
 *  호출하는 함수 : net_proto_ipv6_is_linklocal(), net_proto_ipv6_is_multicast(), netif_findbyname(), net_proto_ipv6_is_unspecified()
 */
unsigned net_proto_ipv6_network (net_ipv6 ip)
{
	/* Link-local fe80::/10 and multicast ff00::/8 are always on-link */
	if (net_proto_ipv6_is_linklocal (ip) || net_proto_ipv6_is_multicast (ip))
		return 0;

	/* Loopback ::1 and unspecified :: are on-link */
	if (ip[0] == 0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0 &&
		ip[4] == 0 && ip[5] == 0 && ip[6] == 0)
		return 0;

	/* Check same /64 prefix as eth0 global IPv6 */
	netif_t *eth = netif_findbyname ("eth0");
	if (eth && !net_proto_ipv6_is_unspecified (eth->ipv6)) {
		if (ip[0] == eth->ipv6[0] && ip[1] == eth->ipv6[1] &&
			ip[2] == eth->ipv6[2] && ip[3] == eth->ipv6[3])
			return 0;
	}

	/* Site-local fec0::/64 (QEMU SLIRP default) or ULA fc00::/7 on local link */
	unsigned short w0 = swap16 (ip[0]);
	if (w0 == 0xfec0 && ip[1] == 0 && ip[2] == 0 && ip[3] == 0)
		return 0;

	return 1;
}

/**
 *  IPv6 묶음 보내기
 *
 *  기능   : Send IPv6 packet over Ethernet
 *  입력   : netif (netif_t*) - 네트워크 장치
 *           packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           ip (proto_ipv6_t*) - IPv6 머리. 길이를 채운다
 *           buf (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 보냈으면 0이 아닌 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → ndp_send_rrequest() → net_proto_ipv6_send()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → ndp_send_rrequest() → net_proto_ipv6_send()
 *  호출하는 곳 : net_proto_icmp6_send(), ndp_send_rrequest(), ndp_send_nbrequest(), ndp_send_nbreply(), net_proto_tcp6_write(), net_proto_udp6_write()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), memcpy(), net_packet_send()
 */
unsigned net_proto_ipv6_send (netif_t *netif, packet_t *packet, proto_ipv6_t *ip, char *buf, unsigned len)
{
	if (!netif || !packet || !ip)
		return 0;

	if (sizeof (proto_ipv6_t) + len > NET_PACKET_MTU + 64)
		return 0;

	ip->ver = 0x60;
	ip->pl_len = swap16 ((unsigned short) len);

	char *buf_ip = (char *) NEW (sizeof (proto_ipv6_t) + len);
	if (!buf_ip)
		return 0;

	memcpy (buf_ip, (char *) ip, sizeof (proto_ipv6_t));
	if (len > 0 && buf)
		memcpy (buf_ip + sizeof (proto_ipv6_t), buf, len);

	unsigned ret = net_packet_send (netif, packet, buf_ip, sizeof (proto_ipv6_t) + len);
	DEL (buf_ip);

	return ret;
}

/**
 *  받은 IPv6 묶음을 종류에 따라 넘기기 (ICMPv6, TCP, UDP)
 *
 *  기능   : Handle received IPv6 packet
 *  입력   : packet (packet_t*) - 이더넷 머리 (보낸 쪽과 받는 쪽의 하드웨어 주소)
 *           buf (char*) - IPv6 머리와 자료
 *           len (unsigned) - 바이트 수
 *  반환   : unsigned - 1 처리함, 0 잘못된 묶음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → (태스크) task_net_packet() → net_packet_handler() → net_proto_ipv6_handler()
 *  호출하는 곳 : net_packet_handler()
 *  호출하는 함수 : net_proto_icmp6_handler(), net_proto_tcp6_handler(), net_proto_udp6_handler()
 */
unsigned net_proto_ipv6_handler (packet_t *packet, char *buf, unsigned len)
{
	if (!packet || !buf || len < sizeof (proto_ipv6_t))
		return 0;

	proto_ipv6_t *ip = (proto_ipv6_t *) buf;

	/* Verify IPv6 version nibble == 6 */
	// [비트] 첫 바이트의 위 4비트 = 버전
	if ((ip->ver >> 4) != 6)
		return 0;

	unsigned data_len = (unsigned) swap16 (ip->pl_len);
	unsigned avail = len - sizeof (proto_ipv6_t);
	if (data_len > avail)
		return 0;

	char *payload = buf + sizeof (proto_ipv6_t);

	switch (ip->nhead) {
		case NET_PROTO_IP_TYPE_ICMP6:
			return net_proto_icmp6_handler (packet, ip, payload, data_len);
		case NET_PROTO_IP_TYPE_TCP6:
			return net_proto_tcp6_handler (packet, ip, payload, data_len, 0);
		case NET_PROTO_IP_TYPE_UDP6:
			return net_proto_udp6_handler (packet, ip, payload, data_len);
	}

	return 1;
}

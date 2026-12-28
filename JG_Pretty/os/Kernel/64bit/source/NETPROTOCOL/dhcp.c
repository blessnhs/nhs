/**
 *  파일 : NETPROTOCOL/dhcp.c
 *
 *  전체 기능 : DHCP: 공유기에서 IP 주소, 게이트웨이, DNS 서버 주소를 자동으로 받는다
 *    주고받는 순서: DISCOVER(주소 주세요) → OFFER(이 주소 쓸래요?) → REQUEST(네, 그 주소요) → ACK(확정)
 *
 *  이 파일을 쓰는 곳 : DriverKernel.c, Main.c, NETWORK/rtl8169.c, NetworkSettings.c, SettingsApp.c, WIN32/Win32API.c
 */
#include "if.h"
#include "ip.h"
#include "dhcp.h"
#include "ndp.h"
#include "dns.h"
#include "socket.h"
#include "hostname.h"
#include "../DynamicMemory.h"
#include "../Utility.h"
#include "../Task.h"

#define DHCP_REQUEST_MAX_LEN 4096

/**
 *  요청의 앞부분 만들기 (하드웨어 주소, 요청 번호 등)
 *
 *  입력   : request (dhcp_request_t) - 보낼 요청
 *           netif (netif_t*) - 네트워크 장치
 *           req_type (char) - 요청의 종류 (BOOTREQUEST)
 *  출력   : request (dhcp_request_t) - 보낼 요청
 *  반환   : int - 앞부분의 바이트 수. 옵션은 이 자리부터 쓴다
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → dhcp_request_header_prepare()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → dhcp_request_header_prepare()
 *  호출하는 곳 : dhcp_config_if()
 *  호출하는 함수 : memset(), memcpy()
 */
int dhcp_request_header_prepare (dhcp_request_t request, netif_t *netif, char req_type)
{
	memset (request.buffer, 0, sizeof (dhcp_bootp_header_t));
	request.bootp_header->op = req_type;
	request.bootp_header->htype = 0x01; /* Ethernet */
	request.bootp_header->hlen = 0x06;  /* 6-byte MAC */
	request.bootp_header->hops = 0x00;
	request.bootp_header->xid = 0x12345678;
	request.bootp_header->secs = 0x0000;
	request.bootp_header->flags = 0x0000;

	request.bootp_header->ciaddr = NET_IPV4_TO_ADDR (0, 0, 0, 0);
	request.bootp_header->yiaddr = NET_IPV4_TO_ADDR (0, 0, 0, 0);
	request.bootp_header->siaddr = NET_IPV4_TO_ADDR (0, 0, 0, 0);
	request.bootp_header->giaddr = NET_IPV4_TO_ADDR (0, 0, 0, 0);

	memcpy (request.bootp_header->chaddr, netif->dev->dev_addr, 6);

	request.bootp_header->sname[0] = 0;
	request.bootp_header->file[0] = 0;

	request.bootp_header->mag_cookie = DHCP_MAGIC_COOKIE;

	return sizeof (dhcp_bootp_header_t);
}

/**
 *  요청에 옵션 하나 더하기 ([종류][길이][값])
 *
 *  입력   : request (dhcp_request_t) - 보낼 요청
 *           option_type (char) - 옵션의 종류
 *           buffer (char*) - 값
 *           buffer_len (int) - 값의 바이트 수
 *           pos (int) - 쓸 자리
 *  출력   : request (dhcp_request_t) - 보낼 요청
 *  반환   : int - 다음 옵션을 쓸 자리
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → dhcp_request_option_add()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → dhcp_request_option_add()
 *  호출하는 곳 : dhcp_config_if()
 *  호출하는 함수 : memcpy()
 */
int dhcp_request_option_add (dhcp_request_t request, char option_type, char *buffer,
	int buffer_len, int pos)
{
	request.buffer[pos] = option_type;
	request.buffer[pos + 1] = (char) buffer_len;
	if (buffer_len > 0 && buffer)
		memcpy (request.buffer + pos + 2, buffer, buffer_len);

	return pos + 2 + buffer_len;
}

/**
 *  랜카드의 주소를 DHCP로 받아 설정하기
 *
 *  기능   : DISCOVER를 최대 네 번 보내고, 답의 옵션에서 서브넷 마스크, 게이트웨이, DNS 서버, 빌린 시간을 읽는다. 다 받으면 랜카드와 DNS에 넣는다
 *  입력   : netif (netif_t*) - 랜카드
 *  반환   : int - 0 성공, 아니면 DHCP_… 오류 번호
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if()
 *  호출하는 곳 : dk_dhcp_task(), BootNetworkDhcpTask(), rtl_auto_dhcp_task(), ns_apply_and_connect(), Click(), w32_JG_NetRunDhcp()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), htonl(), printf(), ndp_send_rrequest(), socket(), memset(), htons(), memcpy(), connect() 외 19개
 */
int dhcp_config_if (netif_t *netif)
{
	net_ipv4 server_addr = INADDR_BROADCAST;
	sockaddr_in server_socket;
	int sock = -1;

	unsigned xid;
	unsigned int pos;
	dhcp_request_t request;

	if (!netif || !netif->dev) {
		printf ("dhcp_config_if is null\n");
		return DHCP_BAD_PARAMETERS;
	}

	/* Trigger IPv6 SLAAC Router Solicitation in parallel */
	ndp_send_rrequest (netif);

	request.buffer = (char *) NEW (DHCP_REQUEST_MAX_LEN);
	if (!request.buffer)
		return DHCP_OUT_OF_MEMORY;

	char *buffer = (char *) NEW (1024);
	if (!buffer) {
		DEL (request.buffer);
		return DHCP_OUT_OF_MEMORY;
	}

	net_ipv4 config_gw = 0x00000000;
	net_ipv4 config_ip = 0x00000000;
	net_ipv4 config_dns = 0x00000000;
	net_ipv4 config_dns2 = 0x00000000;
	net_ipv4 config_mask = NET_IPV4_TO_ADDR (255, 255, 255, 0);
	net_ipv4 config_dhcp = 0x00000000;
	unsigned int config_lease_time = 0;

	int ret = 0;

	if ((sock = socket (AF_INET, SOCK_DGRAM, IPPROTO_UDP)) == -1) {
		printf ("DHCP client -> Can't create socket.\n");
		ret = DHCP_SOCKET_FAILED;
		goto clear;
	}

	memset (&server_socket, 0, sizeof (server_socket));
	server_socket.sin_family = AF_INET;
	server_socket.sin_port = htons (67);
	memcpy (&(server_socket.sin_addr), &server_addr, sizeof (net_ipv4));

	if (connect (sock, (sockaddr *) &server_socket, sizeof (server_socket)) == -1) {
		printf ("DHCP client -> Connection can't be established\n");
		ret = DHCP_CONNECT_FAILED;
		goto clear;
	}

	net_proto_udp_set_netif (sock, netif);
	net_proto_udp_anycast (sock);
	net_proto_udp_port (sock, htons (68));

	pos = dhcp_request_header_prepare (request, netif, DHCP_MESSAGE_TYPE_BOOTREQUEST);
	xid = request.bootp_header->xid;

	buffer[0] = DHCP_OPTION_VALUE_DHCPDISCOVER;
	pos = dhcp_request_option_add (request, DHCP_OPTION_MESSAGE_TYPE, buffer, 1, pos);

	buffer[0] = 0x01;
	memcpy (buffer + 1, netif->dev->dev_addr, 6);
	pos = dhcp_request_option_add (request, DHCP_OPTION_CLIENT_IDENTIFIER, buffer, 7, pos);

	char *hostname = hostname_get ();
	if (hostname && strlen (hostname) > 0 && strlen (hostname) <= 128) {
		unsigned host_len = strlen (hostname);
		pos = dhcp_request_option_add (request, DHCP_OPTION_HOSTNAME, hostname, (int) host_len, pos);
	}

	buffer[0] = DHCP_OPTION_VALUE_SUBNET_MASK;
	buffer[1] = DHCP_OPTION_VALUE_ROUTER;
	buffer[2] = DHCP_OPTION_VALUE_DNS_SERVER;
	buffer[3] = DHCP_OPTION_VALUE_DOMAIN_NAME;
	pos = dhcp_request_option_add (request, DHCP_OPTION_PARAMETER_REQUEST_LIST, buffer, 4, pos);

	/* Append mandatory DHCP END option (0xFF) and pad to BOOTP minimum 300 bytes (RFC 951/2131) */
	request.buffer[pos++] = (char) DHCP_OPTION_END;
	while (pos < 300)
		request.buffer[pos++] = 0;

	/* recv() overwrites request.buffer, so keep the packet for retransmissions */
	char tx_packet[600];
	unsigned int tx_len = pos;
	int request_try = 0;
	xid = (unsigned) GetTickCount () * 1103515245U + 12345U;
	// [비트] 하드웨어 주소의 끝 두 바이트를 섞어 컴퓨터마다 다른 요청 번호를 만든다
	xid ^= ((unsigned) (unsigned char) netif->dev->dev_addr[4] << 8) | (unsigned char) netif->dev->dev_addr[5];
	request.bootp_header->xid = xid;
	memcpy (tx_packet, request.buffer, tx_len);

	int recv_ret = -1;
	for (int attempt = 0; attempt < 4; attempt++) {
		printf ("DHCP client -> sending DISCOVER (%s try %d)\n",
			netif->dev->name ? netif->dev->name : "if", attempt + 1);
		if (send (sock, tx_packet, tx_len, 0) < 0) {
			printf ("DHCP client -> Can't send DISCOVER.\n");
			ret = DHCP_CANT_SEND_REQUEST;
			goto clear;
		}

	recv_dhcpoffer:
		config_ip = 0;
		config_gw = 0;
		config_dns = 0;
		config_dns2 = 0;
		config_dhcp = 0;

		recv_ret = recv (sock, request.buffer, DHCP_REQUEST_MAX_LEN, 0);
		if (recv_ret >= (int) sizeof (dhcp_bootp_header_t))
			break;
	}

	if (recv_ret < (int) sizeof (dhcp_bootp_header_t)) {
		printf ("DHCP client -> Can't receive OFFER (%d)\n", recv_ret);
		ret = DHCP_CANT_RECV_RESPONSE;
		goto clear;
	}

	if (request.bootp_header->mag_cookie != DHCP_MAGIC_COOKIE) {
		printf ("DHCP client -> bad magic (0x%X != 0x%X)\n",
			request.bootp_header->mag_cookie, DHCP_MAGIC_COOKIE);
		ret = DHCP_BAD_PACKET;
		goto clear;
	}

	if (request.bootp_header->xid != xid) {
		goto recv_dhcpoffer;
	}

	config_ip = request.bootp_header->yiaddr;
	pos = sizeof (dhcp_bootp_header_t);

	char dhcpack = 0;
	while ((int) pos < recv_ret) {
		unsigned char opt = (unsigned char) request.buffer[pos];
		if (opt == DHCP_OPTION_PAD) {
			pos += 1;
			continue;
		}
		if (opt == DHCP_OPTION_END)
			break;
		if ((int) pos + 2 > recv_ret) {
			ret = DHCP_BAD_PACKET;
			goto clear;
		}
		unsigned int option_len = (unsigned char) request.buffer[pos + 1];
		pos += 2;
		if ((int) (pos + option_len) > recv_ret) {
			ret = DHCP_BAD_PACKET;
			goto clear;
		}

		switch (opt) {
			case DHCP_OPTION_MESSAGE_TYPE:
				if (option_len != 1) {
					ret = DHCP_BAD_PACKET;
					goto clear;
				}
				switch ((unsigned char) request.buffer[pos]) {
					case DHCP_OPTION_VALUE_DHCPOFFER:
						break;
					case DHCP_OPTION_VALUE_DHCPACK:
						dhcpack = 1;
						break;
					case DHCP_OPTION_VALUE_DHCPNAK:
						ret = DHCP_SRV_DIDNT_UNDERSTAND;
						goto clear;
					default:
						goto recv_dhcpoffer;
				}
				break;
			case DHCP_OPTION_SUBNET_MASK:
				if (option_len >= 4)
					memcpy (&config_mask, request.buffer + pos, sizeof (net_ipv4));
				break;
			case DHCP_OPTION_ROUTER:
				if (option_len >= 4)
					memcpy (&config_gw, request.buffer + pos, sizeof (net_ipv4));
				break;
			case DHCP_OPTION_DNS_SERVER:
				if (option_len >= 4)
					memcpy (&config_dns, request.buffer + pos, sizeof (net_ipv4));
				if (option_len >= 8)
					memcpy (&config_dns2, request.buffer + pos + 4, sizeof (net_ipv4));
				break;
			case DHCP_OPTION_DHCP_SERVER:
				if (option_len >= 4)
					memcpy (&config_dhcp, request.buffer + pos, sizeof (net_ipv4));
				break;
			case DHCP_OPTION_LEASE_TIME:
				if (option_len >= 4) {
					memcpy (&config_lease_time, request.buffer + pos, sizeof (unsigned int));
					config_lease_time = ntohl (config_lease_time);
				}
				break;
		}
		pos += option_len;
	}

	if (dhcpack)
		goto configure;

	pos = dhcp_request_header_prepare (request, netif, DHCP_MESSAGE_TYPE_BOOTREQUEST);
	request.bootp_header->xid = xid;

	buffer[0] = DHCP_OPTION_VALUE_DHCPREQUEST;
	pos = dhcp_request_option_add (request, DHCP_OPTION_MESSAGE_TYPE, buffer, 1, pos);

	memcpy (buffer, &config_ip, 4);
	pos = dhcp_request_option_add (request, DHCP_OPTION_REQUESTED_IP, buffer, 4, pos);

	memcpy (buffer, &config_dhcp, 4);
	pos = dhcp_request_option_add (request, DHCP_OPTION_DHCP_SERVER, buffer, 4, pos);

	request.buffer[pos++] = (char) DHCP_OPTION_END;
	while (pos < 300)
		request.buffer[pos++] = 0;

	tx_len = pos;
	memcpy (tx_packet, request.buffer, tx_len);

send_request:
	printf ("DHCP client -> sending REQUEST (try %d)\n", request_try + 1);
	if (send (sock, tx_packet, tx_len, 0) < 0) {
		printf ("DHCP client -> Can't send REQUEST.\n");
		ret = DHCP_CANT_SEND_REQUEST;
		goto clear;
	}

recv_dhcpack:
	if ((recv_ret = recv (sock, request.buffer, DHCP_REQUEST_MAX_LEN, 0)) < (int) sizeof (dhcp_bootp_header_t)) {
		if (++request_try < 3)
			goto send_request;
		printf ("DHCP client -> Can't receive ACK (%d)\n", recv_ret);
		ret = DHCP_CANT_RECV_RESPONSE;
		goto clear;
	}

	if (request.bootp_header->mag_cookie != DHCP_MAGIC_COOKIE) {
		ret = DHCP_BAD_PACKET;
		goto clear;
	}

	if (request.bootp_header->xid != xid)
		goto recv_dhcpack;

	pos = sizeof (dhcp_bootp_header_t);
	while ((int) pos < recv_ret) {
		unsigned char opt = (unsigned char) request.buffer[pos];
		if (opt == DHCP_OPTION_PAD) {
			pos += 1;
			continue;
		}
		if (opt == DHCP_OPTION_END)
			break;
		if ((int) pos + 2 > recv_ret) {
			ret = DHCP_BAD_PACKET;
			goto clear;
		}
		unsigned int option_len = (unsigned char) request.buffer[pos + 1];
		pos += 2;
		if ((int) (pos + option_len) > recv_ret) {
			ret = DHCP_BAD_PACKET;
			goto clear;
		}

		switch (opt) {
			case DHCP_OPTION_MESSAGE_TYPE:
				if (option_len != 1) {
					ret = DHCP_BAD_PACKET;
					goto clear;
				}
				switch ((unsigned char) request.buffer[pos]) {
					case DHCP_OPTION_VALUE_DHCPOFFER:
						goto recv_dhcpack;
					case DHCP_OPTION_VALUE_DHCPACK:
						break;
					case DHCP_OPTION_VALUE_DHCPNAK:
						ret = DHCP_SRV_DIDNT_UNDERSTAND;
						goto clear;
					default:
						goto recv_dhcpack;
				}
				break;
			case DHCP_OPTION_SUBNET_MASK:
				if (option_len >= 4)
					memcpy (&config_mask, request.buffer + pos, sizeof (net_ipv4));
				break;
			case DHCP_OPTION_ROUTER:
				if (option_len >= 4)
					memcpy (&config_gw, request.buffer + pos, sizeof (net_ipv4));
				break;
			case DHCP_OPTION_DNS_SERVER:
				if (option_len >= 4)
					memcpy (&config_dns, request.buffer + pos, sizeof (net_ipv4));
				if (option_len >= 8)
					memcpy (&config_dns2, request.buffer + pos + 4, sizeof (net_ipv4));
				break;
			case DHCP_OPTION_LEASE_TIME:
				if (option_len >= 4) {
					memcpy (&config_lease_time, request.buffer + pos, sizeof (unsigned int));
					config_lease_time = ntohl (config_lease_time);
				}
				break;
		}
		pos += option_len;
	}

configure:
	{
		char ip_str[20];
		net_proto_ip_convert2 (config_ip, ip_str);
		printf ("DHCP client -> IP: %s", ip_str);
		net_proto_ip_convert2 (config_mask, ip_str);
		printf ("  Mask: %s", ip_str);
		net_proto_ip_convert2 (config_gw, ip_str);
		printf ("  GW: %s", ip_str);
		net_proto_ip_convert2 (config_dns, ip_str);
		printf ("  DNS: %s (lease %ds)\n", ip_str, config_lease_time);
	}

	netif_ip_addr (netif, config_ip, IF_CFG_TYPE_DHCP);
	if (config_mask)
		netif_mask_addr (netif, config_mask);
	if (config_gw)
		netif_gw_addr (netif, config_gw);
	netif_set_default (netif);
	if (config_dns)
		dns_addr (config_dns);
	if (config_dns2)
		dns_addr2 (config_dns2);

clear:
	/* Send one more IPv6 Router Solicitation if SLAAC hasn't completed yet */
	if (netif->cfgv6 != IF_CFG_TYPE_RADVERT) {
		ndp_send_rrequest (netif);
		for (int w = 0; w < 20 && netif->cfgv6 != IF_CFG_TYPE_RADVERT; w++)
			Sleep (10);
	}

	DEL (buffer);
	DEL (request.buffer);
	if (sock >= 0)
		sclose (sock);

	return ret;
}

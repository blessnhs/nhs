/**
 *  파일 : NETPROTOCOL/hostname.c
 *
 *  전체 기능 : 이 컴퓨터의 네트워크 이름. DHCP가 공유기에 알려 줄 때 쓴다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/dhcp.c, NETPROTOCOL/packet.c
 */

#include "hostname.h"
#include "../DynamicMemory.h"

/* global hostname */
static char *net_hostname;

/**
 *  이름 정하기
 *
 *  입력   : name (const char*) - 이름
 *  반환   : unsigned - 1 성공, 0 메모리 부족
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_hostname() → hostname_set()
 *  호출하는 곳 : init_hostname()
 *  호출하는 함수 : FreeMemory(), AllocateMemory(), strlen(), memcpy()
 */
unsigned hostname_set (const char *name)
{
	if (net_hostname)
		DEL (net_hostname);

	unsigned l = strlen (name);
	
	net_hostname = (char *) NEW (sizeof (char) * (l + 1));
	
	if (!net_hostname)
		return 0;
	
	memcpy (net_hostname, name, l);
	net_hostname[l] = '\0';
	
	return 1;
}

/**
 *  이름 얻기
 *
 *  입력   : 없음
 *  반환   : char* - 이름, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → hostname_get()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_JG_NetRunDhcp() → dhcp_config_if() → hostname_get()
 *  호출하는 곳 : dhcp_config_if()
 */
char *hostname_get ()
{
	if (!net_hostname)
		return 0;
	
	return net_hostname;
}

/**
 *  처음 이름 정하기
 *
 *  입력   : 없음
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_hostname()
 *  호출하는 곳 : init_packet()
 *  호출하는 함수 : hostname_set()
 */
unsigned init_hostname ()
{
	net_hostname = 0;
  
	return hostname_set ("CONFIG_HOSTNAME");
}

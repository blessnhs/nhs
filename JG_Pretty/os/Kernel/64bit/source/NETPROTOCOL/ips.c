/*
 *  ZeX/OS
 *  Copyright (C) 2007  Tomas 'ZeXx86' Jedrzejek (zexx86@zexos.org)
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
/**
 *  파일 : NETPROTOCOL/ips.c
 *
 *  전체 기능 : IPS(시리얼 선을 통한 네트워크)의 자리. 지금은 모든 함수가 아무 일도 하지 않고 0을 돌려준다
 *    ZeX/OS에서 가져온 틀로, socket.c의 AF_RS232가 부른다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/socket.c
 */


#include "socket.h"
#include "../Synchronization.h"
#include "../Types.h"

#define IPS_PROTO_CONNECT 	"/#ips#c"
#define IPS_PROTO_CONNECTED 	"/#ips#k"
#define IPS_PROTO_RECV 		"/#ips#r"
#define IPS_PROTO_EOF 		"/#ips#e"
#define IPS_PROTO_CLOSE		"/#ips#q"
#define IPS_PROTO_SOCKET	"/#ips#s"
#define IPS_PROTO_BIND		"/#ips#b"
#define IPS_PROTO_LISTEN	"/#ips#l"
#define IPS_PROTO_ACCEPT	"/#ips#a"
#define IPS_PROTO_FCNTL		"/#ips#f"

/* Mutex for socket function */
MUTEX_CREATE (mutex_ips);

/** Internet Protocol over Serial - IPS **
 *  For easy connection to network
 */

/**
 *  소켓 만들기 (구현 안 됨)
 *
 *  입력   : 없음
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → ips_socket()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → ips_socket()
 *  호출하는 곳 : socket()
 */
int ips_socket ()
{
	int len = 0;
	int fd = 0;

/*	char cmd[] = IPS_PROTO_SOCKET;
	ips_send2 (fd, cmd, 7);

	Lock (&mutex_ips);

	char num[5];
	num[0] = rs232_read ();
	num[1] = rs232_read ();
	num[2] = rs232_read ();
	num[3] = rs232_read ();

	fd = num[0] | (num[1] << 8) | (num[2] << 16) | (num[3] << 24);

//	printf ("ips_socket (): %d\n", fd);

	Unlock (&mutex_ips);
*/
	return fd;
}

/**
 *  연결하기 (구현 안 됨)
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in*) - 주소와 포트
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → ips_connect()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → ips_connect()
 *  호출하는 곳 : connect()
 */
int ips_connect (int fd, sockaddr_in *addr)
{
	int len = 0;
	/*
	char data[40];
	char ip[32];

	if (!net_proto_ip_convert2 (addr->sin_addr, ip))
		return 0;

	sprintf (data, IPS_PROTO_CONNECT " %s %d", ip, addr->sin_port);

	ips_send2 (fd, data, strlen (data));

	Lock (&mutex_ips);

	char num[5];
	num[0] = rs232_read ();
	num[1] = rs232_read ();
	num[2] = rs232_read ();
	num[3] = rs232_read ();

	len = num[0] | (num[1] << 8) | (num[2] << 16) | (num[3] << 24);

	Unlock (&mutex_ips);
*/
	return len;
}

/**
 *  보내기 (구현 안 됨)
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (size_t) - 바이트 수
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → ips_send22()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → ips_send22()
 *  호출하는 곳 : send()
 */
int ips_send22 (int fd, char *msg, size_t size)
{
	int len = 0;
	/*
	Lock (&mutex_ips);

	rs232_write ((unsigned char) size);
	rs232_write ((unsigned char) (size >> 8));
	rs232_write ((unsigned char) (size >> 16));
	rs232_write ((unsigned char) (size >> 24));

	rs232_write ((unsigned char) fd);
	rs232_write ((unsigned char) (fd >> 8));
	rs232_write ((unsigned char) (fd >> 16));
	rs232_write ((unsigned char) (fd >> 24));

	while (len != size) {
		rs232_write (msg[len]);
		len ++;
	}

//	printf ("send (%d): %d, '%s', %d\n", len, fd, msg, size);

	Unlock (&mutex_ips);
*/
	return len;
}

/**
 *  받기 (구현 안 됨)
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (size_t) - 바이트 수
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → ips_recv()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv() → ips_recv()
 *  호출하는 곳 : recv()
 */
int ips_recv (int fd, char *msg, size_t size)
{
	int len = 0;
	/*
	char data[40];

	sprintf (data, IPS_PROTO_RECV " %d", size);
	ips_send2 (fd, data, strlen (data));

	Lock (&mutex_ips);

	char num[5];
	num[0] = rs232_read ();
	num[1] = rs232_read ();
	num[2] = rs232_read ();
	num[3] = rs232_read ();

	len = num[0] | (num[1] << 8) | (num[2] << 16) | (num[3] << 24);

	if (len < 1) {
		Unlock (&mutex_ips);
		return len;
	}

	if (len > size) {
		Unlock (&mutex_ips);
		return -2;
	}

	int l = 0;
	while (l != len) {
		msg[l] = rs232_read ();
		l ++;
	}

	Unlock (&mutex_ips);
*/
	return len;
}

/**
 *  포트 정하기 (구현 안 됨)
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in*) - 주소와 포트
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind() → ips_bind()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind() → ips_bind()
 *  호출하는 곳 : bind()
 */
int ips_bind (int fd, sockaddr_in *addr)
{
	int ret = 0;
	/*
	char data[40];

	ips_send2 (fd, data, strlen (data));

	Lock (&mutex_ips);

	char num[5];
	num[0] = rs232_read ();
	num[1] = rs232_read ();
	num[2] = rs232_read ();
	num[3] = rs232_read ();

	ret = num[0] | (num[1] << 8) | (num[2] << 16) | (num[3] << 24);

	Unlock (&mutex_ips);
*/
	return ret;
}

/**
 *  기다리기 (구현 안 됨)
 *
 *  입력   : fd (int) - 소켓 번호
 *           backlog (int) - 기다릴 수 있는 연결의 수 (쓰지 않는다)
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_listen() → listen() → ips_listen()
 *  호출하는 곳 : listen()
 */
int ips_listen (int fd, int backlog)
{
	int ret = 0;

/*	char data[40];

	sprintf (data, IPS_PROTO_LISTEN " %d", backlog);
	ips_send2 (fd, data, strlen (data));

	Lock (&mutex_ips);

	char num[5];
	num[0] = rs232_read ();
	num[1] = rs232_read ();
	num[2] = rs232_read ();
	num[3] = rs232_read ();

	ret = num[0] | (num[1] << 8) | (num[2] << 16) | (num[3] << 24);

	Unlock (&mutex_ips);
*/
	return ret;
}

/**
 *  연결 받기 (구현 안 됨)
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_in*) - 주소와 포트
 *           addrlen (socklen_t*) - 주소 구조체의 크기 (쓰지 않거나 채워 준다)
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_accept() → accept() → ips_accept()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → accept() → ips_accept()
 *  호출하는 곳 : accept()
 */
int ips_accept (int fd, sockaddr_in *addr, socklen_t *addrlen)
{
	int ret = 0;
/*
	char cmd[] = IPS_PROTO_ACCEPT;
	ips_send2 (fd, cmd, 7);

	Lock (&mutex_ips);

	char num[5];
	num[0] = rs232_read ();
	num[1] = rs232_read ();
	num[2] = rs232_read ();
	num[3] = rs232_read ();

	ret = num[0] | (num[1] << 8) | (num[2] << 16) | (num[3] << 24);

	Unlock (&mutex_ips);
*/
	return ret;
}

/**
 *  닫기 (구현 안 됨)
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → ips_close()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → ips_close()
 *  호출하는 곳 : sclose()
 */
int ips_close (int fd)
{
//	Lock (&mutex_ips);

//	char cmd[] = IPS_PROTO_CLOSE;
//	ips_send2 (fd, cmd, 7);
	
//	printf ("ips_close (%d)\n", fd);

//	Unlock (&mutex_ips);

	return 1;
}

/**
 *  표시 바꾸기 (구현 안 됨)
 *
 *  입력   : fd (int) - 소켓 번호
 *           cmd (int) - 명령 (F_GETFL = 표시 읽기, F_SETFL = 표시 바꾸기)
 *           arg (long) - 새 표시 (O_NONBLOCK 등)
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ioctlsocket() → sfcntl() → ips_fcntl()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → sfcntl() → ips_fcntl()
 *  호출하는 곳 : sfcntl()
 */
int ips_fcntl (int fd, int cmd, long arg)
{
	int ret = 0;

	char data[40];
/*
	sprintf (data, IPS_PROTO_FCNTL " %d %ld", cmd, arg);
	ips_send2 (fd, data, strlen (data));

	Lock (&mutex_ips);

	char num[5];
	num[0] = rs232_read ();
	num[1] = rs232_read ();
	num[2] = rs232_read ();
	num[3] = rs232_read ();

	ret = num[0] | (num[1] << 8) | (num[2] << 16) | (num[3] << 24);

	Unlock (&mutex_ips);
*/
	return ret;
}


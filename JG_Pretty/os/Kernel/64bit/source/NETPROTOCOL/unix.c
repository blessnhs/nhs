/*
 *  ZeX/OS
 *  Copyright (C) 2009  Tomas 'ZeXx86' Jedrzejek (zexx86@zexos.org)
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
 *  파일 : NETPROTOCOL/unix.c
 *
 *  전체 기능 : UNIX 소켓: 네트워크를 거치지 않고 같은 컴퓨터 안의 프로그램끼리 주고받는 소켓
 *    경로(글자)를 주소로 쓴다. ZeX/OS의 코드를 바탕으로 한다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/socket.c, NETPROTOCOL/packet.c
 */

#include "file.h"
#include "fd.h"
#include "net.h"
#include "if.h"
#include "packet.h"
#include "socket.h"
#include "unix.h"
#include "../Errno.h"
#include "../DynamicMemory.h"
#include "../Task.h"

proto_unix_conn_t proto_unix_conn_list;
proto_unix_backlog_t proto_unix_backlog_list;

/* prototypes */
int net_proto_unix_read_cache (proto_unix_conn_t *conn, char *data, unsigned len);
int net_proto_unix_write (proto_unix_conn_t *conn, char *data, unsigned len);
proto_unix_conn_t *net_proto_unix_conn_find (int fd);
proto_unix_conn_t *net_proto_unix_conn_findbypath (char *path);
int net_proto_unix_conn_set (proto_unix_conn_t *conn, char *path, unsigned char bind);
unsigned net_proto_unix_conn_del (proto_unix_conn_t *conn);
int net_proto_unix_conn_add ();
int net_proto_unix_backlog_add (proto_unix_conn_t *conn, proto_unix_conn_t *session);

/**
 *  소켓에 UNIX 연결 만들기
 *
 *  기능   : Unix protocol
 *           User-friendly socket functions
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_unix_socket()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_unix_socket()
 *  호출하는 곳 : socket()
 *  호출하는 함수 : net_proto_unix_conn_add()
 */
int net_proto_unix_socket (fd_t *fd)
{
	return net_proto_unix_conn_add (fd);
}

/**
 *  경로에서 기다리는 소켓에 연결하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_un*) - 경로를 담은 주소
 *  반환   : int - 0 이상 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_unix_connect()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_unix_connect()
 *  호출하는 곳 : connect()
 *  호출하는 함수 : net_proto_unix_conn_findbypath(), net_proto_unix_conn_find(), net_proto_unix_conn_set(), net_proto_unix_backlog_add(), GetTickCount(), Schedule()
 */
int net_proto_unix_connect (int fd, sockaddr_un *addr)
{
	int ret = -1;

	proto_unix_conn_t *session = net_proto_unix_conn_findbypath (addr->sun_path);

	if (!session)
		return -1;

	proto_unix_conn_t *conn = net_proto_unix_conn_find (fd);

	if (!conn)
		return -1;

	ret = net_proto_unix_conn_set (conn, addr->sun_path, 0);

	if (!net_proto_unix_backlog_add (session, conn))
		return -1;

	//conn->session = session;

	unsigned long stime = GetTickCount();

	/* blocking mode */
	// [비트] 기다리는 소켓이면 상대가 받을 때까지 쉰다
	if (!(conn->flags & O_NONBLOCK)) {
		if (!ret)
			return -1;
	
		for (;;) {
			Schedule ();

			/* timeout for 3s */
			if ((stime+3000) < GetTickCount())
				return -1;

			if (conn->state == PROTO_UNIX_CONN_STATE_ESTABILISHED) {
				ret = 0;
				break;
			}
		}
	} else
	/* non-blocking mode */
		return -1;

	return ret;
}

/**
 *  자료 보내기 (상대의 버퍼에 바로 넣는다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           msg (char*) - 자료를 담은 곳
 *           size (unsigned) - 바이트 수
 *  반환   : int - 바이트 수, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_unix_send()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_unix_send()
 *  호출하는 곳 : send()
 *  호출하는 함수 : net_proto_unix_conn_find(), net_proto_unix_write()
 */
int net_proto_unix_send (int fd, char *msg, unsigned size)
{
	proto_unix_conn_t *conn = net_proto_unix_conn_find (fd);

	if (!conn)
		return -1;

	int ret = net_proto_unix_write (conn, msg, size);

	if (ret) {
		/* blocking mode */
		// [비트] 기다리지 않는 소켓인지 본다 (지금은 하는 일이 같다)
		if (!(conn->flags & O_NONBLOCK)) {
			
		} else {
		/* non-blocking mode */
		/* TODO: ? */
			
		}
	}

	return size;
}

/**
 *  자료 받기 (최대 10초 기다린다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           size (unsigned) - 바이트 수
 *  출력   : msg (char*) - 받은 자료
 *  반환   : int - 바이트 수, 시간이 지나면 0, 실패하면 음수
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_recv() → recv() → net_proto_unix_recv()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → recv() → net_proto_unix_recv()
 *  호출하는 곳 : recv()
 *  호출하는 함수 : FreeMemory(), net_proto_unix_conn_find(), GetTickCount(), Schedule(), memcpy()
 */
int net_proto_unix_recv (int fd, char *msg, unsigned size)
{
	proto_unix_conn_t *conn = net_proto_unix_conn_find (fd);

	if (!conn)
		return -3;

	if (!msg)
		return -4;

	int ret = 0;

	/* blocking mode */
	// [비트] 기다리는 소켓이면 자료가 올 때까지 쉰다
	if (!(conn->flags & O_NONBLOCK)) {
		unsigned long stime = GetTickCount();

		while (!conn->len) {
			if ((stime+10000) < GetTickCount())
				return 0;

			Schedule ();
		}
	} else {
		if (!conn->len)
			return 0;
	}

	if (!conn->data)
		return -5;

	if (conn->len >= size)
		return -2;

	ret = conn->len;

	if (conn->len > 0)
		memcpy (msg, conn->data, conn->len);

	conn->len = 0;

	DEL (conn->data);

	return ret;
}


/**
 *  연결 닫기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : int - 1 성공, -1 그런 소켓이 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_unix_close()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_unix_close()
 *  호출하는 곳 : sclose()
 *  호출하는 함수 : net_proto_unix_conn_find(), net_proto_unix_conn_del()
 */
int net_proto_unix_close (int fd)
{
	proto_unix_conn_t *conn = net_proto_unix_conn_find (fd);

	if (!conn)
		return -1;

	int ret = net_proto_unix_conn_del (conn);

	return ret;
}

/**
 *  소켓의 표시 읽거나 바꾸기
 *
 *  입력   : fd (int) - 소켓 번호
 *           cmd (int) - 명령 (F_GETFL = 표시 읽기, F_SETFL = 표시 바꾸기)
 *           arg (long) - 새 표시 (O_NONBLOCK 등)
 *  반환   : int - 표시 또는 0, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_ioctlsocket() → sfcntl() → net_proto_unix_fcntl()
 *           또는 부트로더 → START → Main() → … → [gs_vstCommandTable] HttpCmd() → HTTP_Get() → http_get_once() → sfcntl() → net_proto_unix_fcntl()
 *  호출하는 곳 : sfcntl()
 *  호출하는 함수 : net_proto_unix_conn_find()
 */
int net_proto_unix_fcntl (int fd, int cmd, long arg)
{
	proto_unix_conn_t *conn = net_proto_unix_conn_find (fd);

	if (!conn)
		return -1;

	switch (cmd) {
		case F_GETFL:
			return conn->flags;
		case F_SETFL:
			conn->flags = arg;
			return 0;
	}

	return -1;
}

/**
 *  소켓에 경로 정하기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addr (sockaddr_un*) - 경로를 담은 주소
 *           len (socklen_t) - 주소 구조체의 크기 (쓰지 않는다)
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_bind() → bind() → net_proto_unix_bind()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → bind() → net_proto_unix_bind()
 *  호출하는 곳 : bind()
 *  호출하는 함수 : net_proto_unix_conn_find(), net_proto_unix_conn_set()
 */
int net_proto_unix_bind (int fd, sockaddr_un *addr, socklen_t len)
{
	proto_unix_conn_t *conn = net_proto_unix_conn_find (fd);

	if (!conn)
		return -1;

	int ret = net_proto_unix_conn_set (conn, addr->sun_path, 1);

	if (ret)
		return 0;

	return -1;
}

/**
 *  기다리기 시작하기 (따로 할 일이 없다)
 *
 *  입력   : fd (int) - 소켓 번호
 *           backlog (int) - 기다릴 수 있는 연결의 수 (쓰지 않는다)
 *  반환   : int - 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_listen() → listen() → net_proto_unix_listen()
 *  호출하는 곳 : listen()
 */
int net_proto_unix_listen (int fd, int backlog)
{
	/* TODO */

	return 0;
}

/**
 *  들어온 연결 하나 받기
 *
 *  입력   : fd (int) - 소켓 번호
 *           addrlen (socklen_t*) - 주소 구조체의 크기 (쓰지 않거나 채워 준다)
 *  출력   : addr (sockaddr_un*) - 쓰지 않는다
 *  반환   : int - 새 소켓 번호, 실패하면 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_accept() → accept() → net_proto_unix_accept()
 *           또는 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR() → accept() → net_proto_unix_accept()
 *  호출하는 곳 : accept()
 *  호출하는 함수 : FreeMemory(), net_proto_unix_conn_find(), Schedule(), fd_create(), net_proto_unix_conn_add(), net_proto_unix_conn_set()
 */
int net_proto_unix_accept (int fd, sockaddr_un *addr, socklen_t *addrlen)
{
	proto_unix_conn_t *conn = net_proto_unix_conn_find (fd);

	if (!conn)
		return -1;

	unsigned i = 0;

	proto_unix_backlog_t *backlog = 0;

	/* blocking mode */
	// [비트] 기다리는 소켓이면 요청이 올 때까지 쉰다
	if (!(conn->flags & O_NONBLOCK)) {
		while (!i) {
			for (backlog = proto_unix_backlog_list.next; backlog != &proto_unix_backlog_list; backlog = backlog->next) {
				if (backlog->conn == conn) {
					i = 1;
					break;
				}
			}
	
			Schedule ();
		}
	} else {
	/* non-blocking mode */
		for (backlog = proto_unix_backlog_list.next; backlog != &proto_unix_backlog_list; backlog = backlog->next) {
			if (backlog->conn == conn) {
				i = 1;
				break;
			}
		}
	}

	if (!i)
		return -1;

	fd_t *fd_new = fd_create (FD_SOCK);
	
	if (!fd_new)
		return -1;
	
	net_proto_unix_conn_add (fd_new);

	proto_unix_conn_t *conn_new = net_proto_unix_conn_find (fd_new->id);

	if (!conn_new)
		return -1;

	backlog->session->session = conn_new;
	backlog->session->state = PROTO_UNIX_CONN_STATE_ESTABILISHED;

	net_proto_unix_conn_set (conn_new, conn->path, 0);

	conn_new->session = (void *) backlog->session;

	/* remove from queue accepted connection */
	backlog->next->prev = backlog->prev;
	backlog->prev->next = backlog->next;

	DEL (backlog);

	return fd_new->id;
}

/** UNIX protocol
 *  hardcore code :P
 */

/**
 *  상대 연결의 버퍼에 자료 더하기
 *
 *  입력   : conn (proto_unix_conn_t*) - 연결
 *           data (char*) - 자료
 *           len (unsigned) - 바이트 수
 *  반환   : int - 상대의 버퍼에 쌓인 바이트 수, 실패하면 0 또는 -1
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_send() → send() → net_proto_unix_send() → net_proto_unix_write()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → send() → net_proto_unix_send() → net_proto_unix_write()
 *  호출하는 곳 : net_proto_unix_send()
 *  호출하는 함수 : AllocateMemory(), krealloc(), memcpy()
 */
int net_proto_unix_write (proto_unix_conn_t *conn, char *data, unsigned len)
{
	if (!data || !conn || !len)
		return 0;

	conn = (proto_unix_conn_t *) conn->session;

	if (!conn)
		return 0;

	if (!conn->len)
		conn->data = (char *) NEW (sizeof (char) * (len + 1));
	else
		conn->data = (char *) krealloc (conn->data, (sizeof (char) * (conn->len+len)));

	if (!conn->data)
		return -1;

	memcpy (conn->data+conn->len, data, len);

	conn->len += len;

	return conn->len;
}


/**
 *  연결을 하나 만들어 목록에 넣기
 *
 *  기능   : Create new UNIX connection
 *  입력   : fd (fd_t*) - 소켓의 번호표
 *  반환   : int - 0 성공, -1 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → net_proto_unix_socket() → net_proto_unix_conn_add()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → net_proto_unix_socket() → net_proto_unix_conn_add()
 *  호출하는 곳 : net_proto_unix_socket(), net_proto_unix_accept()
 *  호출하는 함수 : AllocateMemory(), errno_set(), memset()
 */
int net_proto_unix_conn_add (fd_t *fd)
{
	proto_unix_conn_t *conn;

	/* alloc and init context */
	conn = (proto_unix_conn_t *) NEW (sizeof (proto_unix_conn_t));

	if (!conn) {
		errno_set (ENOMEM);
		return -1;
	}

	memset (conn, 0, sizeof (proto_unix_conn_t));

	conn->flags = 0;
	conn->path = 0;
	conn->session = 0;

	conn->fd = fd->id;

	/* add into list */
	conn->next = &proto_unix_conn_list;
	conn->prev = proto_unix_conn_list.prev;
	conn->prev->next = conn;
	conn->next->prev = conn;

	return 0;
}

/**
 *  연결의 경로 정하기
 *
 *  기능   : Setup new connection
 *  입력   : conn (proto_unix_conn_t*) - 연결
 *           path (char*) - 경로
 *           bind (unsigned char) - 1이면 기다리는 쪽
 *  반환   : int - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_unix_connect() → net_proto_unix_conn_set()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_unix_connect() → net_proto_unix_conn_set()
 *  호출하는 곳 : net_proto_unix_connect(), net_proto_unix_bind(), net_proto_unix_accept()
 *  호출하는 함수 : AllocateMemory(), strlen(), memcpy()
 */
int net_proto_unix_conn_set (proto_unix_conn_t *conn, char *path, unsigned char bind)
{
	if (!conn)
		return 0;

	unsigned l = strlen (path);

	if (!l)
		return 0;

	conn->path = (char *) NEW (sizeof (char) * (l + 1)); 

	if (!conn->path)
		return 0;

	memcpy (conn->path, path, l);
	conn->path[l] = '\0';

	conn->len = 0;
	conn->data = 0;
	conn->bind = bind;

	return 1;
}

/**
 *  연결을 목록에서 빼고 지우기
 *
 *  기능   : Delete existing connection from list
 *  입력   : conn (proto_unix_conn_t*) - 연결
 *  반환   : unsigned - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → net_proto_unix_close() → net_proto_unix_conn_del()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → sclose() → net_proto_unix_close() → net_proto_unix_conn_del()
 *  호출하는 곳 : net_proto_unix_close()
 *  호출하는 함수 : FreeMemory()
 */
unsigned net_proto_unix_conn_del (proto_unix_conn_t *conn)
{
	if (!conn)
		return 0;

	if (conn->len)
		DEL (conn->data);

	if (conn->path)
		DEL (conn->path);

	conn->len = 0;

	conn->next->prev = conn->prev;
	conn->prev->next = conn->next;

	DEL (conn);

	return 1;
}

/**
 *  소켓 번호로 연결 찾기
 *
 *  입력   : fd (int) - 소켓 번호
 *  반환   : proto_unix_conn_t* - 연결, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_unix_connect() → net_proto_unix_conn_find()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_unix_connect() → net_proto_unix_conn_find()
 *  호출하는 곳 : net_proto_unix_connect(), net_proto_unix_send(), net_proto_unix_recv(), net_proto_unix_close(), net_proto_unix_fcntl(), net_proto_unix_bind(), net_proto_unix_accept()
 */
proto_unix_conn_t *net_proto_unix_conn_find (int fd)
{
	proto_unix_conn_t *conn = NULL;
	for (conn = proto_unix_conn_list.next; conn != &proto_unix_conn_list; conn = conn->next) {
		if (conn->fd == fd)
			return conn;
	}
	
	return 0;
}

/**
 *  경로에서 기다리는 연결 찾기
 *
 *  입력   : path (char*) - 경로
 *  반환   : proto_unix_conn_t* - 연결, 없으면 0
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_unix_connect() → net_proto_unix_conn_findbypath()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_unix_connect() → net_proto_unix_conn_findbypath()
 *  호출하는 곳 : net_proto_unix_connect()
 *  호출하는 함수 : strcmp()
 */
proto_unix_conn_t *net_proto_unix_conn_findbypath (char *path)
{
	proto_unix_conn_t *conn = NULL;
	for (conn = proto_unix_conn_list.next; conn != &proto_unix_conn_list; conn = conn->next) {
		if (!conn->path)
			continue;

		if (!strcmp (conn->path, path) && conn->bind)
			return conn;
	}
	
	return 0;
}

/**
 *  연결 요청을 기다리는 쪽의 줄에 넣기
 *
 *  기능   : Create new UNIX backlog stamp
 *  입력   : conn (proto_unix_conn_t*) - 연결
 *           session (proto_unix_conn_t*) - 연결을 요청한 쪽
 *  반환   : int - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_connect() → connect() → net_proto_unix_connect() → net_proto_unix_backlog_add()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → connect() → net_proto_unix_connect() → net_proto_unix_backlog_add()
 *  호출하는 곳 : net_proto_unix_connect()
 *  호출하는 함수 : AllocateMemory()
 */
int net_proto_unix_backlog_add (proto_unix_conn_t *conn, proto_unix_conn_t *session)
{
	if (!conn)
		return 0;

	proto_unix_backlog_t *backlog;

	/* alloc and init context */
	backlog = (proto_unix_backlog_t *) NEW (sizeof (proto_unix_backlog_t));

	if (!backlog)
		return 0;

	backlog->conn = conn;
	backlog->session = session;

	/* add into list */
	backlog->next = &proto_unix_backlog_list;
	backlog->prev = proto_unix_backlog_list.prev;
	backlog->prev->next = backlog;
	backlog->next->prev = backlog;
	
	return 1;
}

/**
 *  UNIX 소켓 목록 준비
 *
 *  기능   : init of unix protocol
 *  입력   : 없음
 *  반환   : unsigned - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_packet() → init_net_proto_unix()
 *  호출하는 곳 : init_packet()
 */
unsigned init_net_proto_unix ()
{
	proto_unix_conn_list.next = &proto_unix_conn_list;
	proto_unix_conn_list.prev = &proto_unix_conn_list;

	proto_unix_backlog_list.next = &proto_unix_backlog_list;
	proto_unix_backlog_list.prev = &proto_unix_backlog_list;

	return 1;
}

/*
 *  ZeX/OS
 *  Copyright (C) 2008  Tomas 'ZeXx86' Jedrzejek (zexx86@zexos.org)
 *  Copyright (C) 2009  Martin 'povik' Poviser (martin.povik@gmail.com)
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
 *  파일 : NETPROTOCOL/fd.c
 *
 *  전체 기능 : 파일과 소켓의 번호표(fd). 소켓을 만들 때마다 비어 있는 번호를 하나 준다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/socket.c, NETPROTOCOL/tcp6.c, NETPROTOCOL/fcntl.c, NETPROTOCOL/tcp.c, NETPROTOCOL/unix.c, Main.c
 */

#include "fd.h"
#include "../Errno.h"
#include "../Utility.h"
#include "../DynamicMemory.h"
#include "../Synchronization.h"

fd_t fd_list;
static MUTEX mutex_fd;	/* Programs with many threads open and close sockets at the same time */

/**
 *  번호로 번호표 찾기
 *
 *  입력   : id (int) - 번호
 *  반환   : fd_t* - 번호표, 없으면 0
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_fd() → fd_create() → fd_get()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_closesocket() → sclose() → fd_get()
 *  호출하는 곳 : fd_create(), fcntl(), socket_enable_v4mapped(), sclose()
 *  호출하는 함수 : Lock(), Unlock()
 */
fd_t *fd_get (int id)
{
	fd_t *fd, *found = 0;
	Lock (&mutex_fd);
	for (fd = fd_list.next; fd != &fd_list; fd = fd->next) {
		if (fd->id == (unsigned) id) {
			found = fd;
			break;
		}
	}
	Unlock (&mutex_fd);

	return found;
}

/**
 *  새 번호표 만들기
 *
 *  입력   : flags (int) - 종류 (FD_SOCK = 소켓)
 *  반환   : fd_t* - 번호표, 실패하면 0
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_fd() → fd_create()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → fd_create()
 *  호출하는 곳 : init_fd(), socket(), net_proto_tcp_accept(), net_proto_tcp6_accept(), net_proto_unix_accept()
 *  호출하는 함수 : AllocateMemory(), FreeMemory(), errno_set(), Lock(), fd_get(), Unlock()
 */
fd_t *fd_create (int flags)
{
	int id = 0;
	fd_t *fd = NEW (sizeof (fd_t));

	if (!fd) {
		errno_set (ENOMEM);
		return 0;
	}
	
	Lock (&mutex_fd);
	while (id >= 0) {
		id ++;
		if (!fd_get (id))
			break;
	}
	
	if (id < 0) {
		Unlock (&mutex_fd);
		DEL (fd);
		errno_set (ENFILE);
		return 0;
	}
	
	fd->id = id;
	fd->flags = flags;

	fd->e = 1;
	fd->s = (char *) 0;
	fd->p = 0;
	fd->path = 0;
//	fd->proc = 0;

	/* add into list */
	fd->next = &fd_list;
	fd->prev = fd_list.prev;
	fd->prev->next = fd;
	fd->next->prev = fd;
	Unlock (&mutex_fd);

	return fd;
}

/**
 *  번호표를 목록에서 빼고 지우기
 *
 *  입력   : fd (fd_t*) - 번호표
 *  반환   : int - 1 성공, 0 실패
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → fd_delete()
 *           또는 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → dhcp_config_if() → socket() → fd_delete()
 *  호출하는 곳 : socket(), sclose(), net_proto_tcp6_accept()
 *  호출하는 함수 : FreeMemory(), Lock(), Unlock()
 */
int fd_delete (fd_t *fd)
{
	if (!fd)
		return 0;

	if (fd->path)
		DEL (fd->path);
	
	fd->s = 0;
	fd->e = 0;
	fd->flags = 0;
	fd->id = 0;
	fd->p = 0;
//	fd->dev = 0;
//	fd->proc = 0;
	
	/* delete old file descriptor from fd_list */
	Lock (&mutex_fd);
	fd->next->prev = fd->prev;
	fd->prev->next = fd->next;
	Unlock (&mutex_fd);

	DEL (fd);

	return 1;
}

/**
 *  목록을 준비하고 표준 입력과 출력의 번호표 만들기
 *
 *  입력   : 없음
 *  반환   : unsigned int - 1
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_fd()
 *  호출하는 곳 : InitNetwork()
 *  호출하는 함수 : InitializeMutex(), fd_create()
 */
unsigned int init_fd ()
{
	fd_list.next = &fd_list;
	fd_list.prev = &fd_list;
	InitializeMutex (&mutex_fd);

	/* HACK: first we need create file descriptor 0 and 1 for stdout and stdin */
	stdin = fd_create (0);
	stdout = fd_create (0);

	return 1;
}

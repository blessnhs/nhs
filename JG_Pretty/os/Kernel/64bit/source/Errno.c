/**
 *  파일 : Errno.c
 *
 *  전체 기능 : C 라이브러리의 errno(마지막 오류 번호)
 *    한 개의 값을 모든 태스크가 함께 쓴다
 *
 *  이 파일을 쓰는 곳 : NETPROTOCOL/fd.c, NETPROTOCOL/socket.c, NETPROTOCOL/tcp.c, NETPROTOCOL/tcp6.c, NETPROTOCOL/udp.c, NETPROTOCOL/udp6.c, NETPROTOCOL/unix.c
 */


#include "Errno.h"

static int *errno;	/* shared errno variable */

/**
 *  오류 번호 저장
 *
 *  입력   : error (int) - 저장할 오류 번호 (Errno.h의 E...)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → InitNetwork() → init_fd() → fd_create() → errno_set()
 *           또는 Win32 앱 → [gs_vWin32Exports] w32_socket() → socket() → errno_set()
 *  호출하는 곳 : fd_create(), socket(), net_proto_tcp_socket(), net_proto_tcp6_conn_add(), net_proto_udp_conn_add(), net_proto_udp6_conn_add(), net_proto_unix_conn_add()
 */
void errno_set (int error)
{
	*errno = error;
}

/**
 *  오류 번호 읽기
 *
 *  입력   : 없음
 *  반환   : int - 마지막에 저장한 오류 번호
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
int errno_get ()
{
	return *errno;
}

/**
 *  errno의 위치 정하기
 *
 *  입력   : 없음
 *  반환   : unsigned int - 항상 1
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
unsigned int init_errno ()
{
	errno = (int *) ERRNO_ADDRESS;

	return 1;
}

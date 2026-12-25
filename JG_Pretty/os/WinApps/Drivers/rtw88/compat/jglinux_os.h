/* jglinux_os.h - 호환 계층을 시작하고 끝내는 함수 (rtwlane.c가 부른다) */
#ifndef JGLINUX_OS_H
#define JGLINUX_OS_H
#include "jglinux.h"
NTSTATUS jg_linux_start( void );
void     jg_linux_stop( void );
#endif /* JGLINUX_OS_H */

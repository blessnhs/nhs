/**
 *  파일 : VNCViewer.h
 *
 *  전체 기능 : 원격 화면(VNCViewer.c)의 함수
 */
#ifndef __VNC_VIEWER_H__
#define __VNC_VIEWER_H__

#include "Types.h"

void VNCViewerTask(void);
BOOL LaunchVNCViewer(const char* szHost, int iPort);

#endif /* __VNC_VIEWER_H__ */

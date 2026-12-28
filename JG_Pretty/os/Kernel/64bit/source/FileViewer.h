/**
 *  파일 : FileViewer.h
 *
 *  전체 기능 : 파일 보기 창(FileViewer.c)의 함수
 */
#ifndef __FILEVIEWER_H__
#define __FILEVIEWER_H__

#include "Types.h"

void FileViewerTask( void );
BOOL LaunchFileViewer( const char* pcFilePath );

#endif /* __FILEVIEWER_H__ */

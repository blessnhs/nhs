/**
 *  파일 : STORAGE/disk_health.h
 *
 *  전체 기능 : 디스크의 건강 상태를 읽는 함수 선언
 */
#ifndef __STORAGE_DISK_HEALTH_H__
#define __STORAGE_DISK_HEALTH_H__

#include "../FS/vfs.h"

void DiskHealth_Read(const BLOCKDEV* dev, DISKHEALTH* out);

#endif /* __STORAGE_DISK_HEALTH_H__ */

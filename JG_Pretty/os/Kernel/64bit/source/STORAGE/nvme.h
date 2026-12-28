/**
 *  파일 : STORAGE/nvme.h
 *
 *  전체 기능 : NVMe 드라이버의 함수 선언
 */
#ifndef __STORAGE_NVME_H__
#define __STORAGE_NVME_H__

#include "../Types.h"
#include "../PCI.h"

#define NVME_MAX_CONTROLLERS    4
#define NVME_MAX_DRIVES         8

void nvme_installDevice(pciDev_t* pciDev);
int  nvme_getDriveCount(void);
QWORD nvme_getDriveSectorCount(int driveIdx);
DWORD nvme_getDriveSectorSize(int driveIdx);
const char* nvme_getDriveModel(int driveIdx);
BOOL nvme_getHealth(int driveIdx, BYTE* page);
BOOL nvme_readSectors(int driveIdx, QWORD lba, DWORD count, void* buffer);
BOOL nvme_writeSectors(int driveIdx, QWORD lba, DWORD count, const void* buffer);

#endif /* __STORAGE_NVME_H__ */

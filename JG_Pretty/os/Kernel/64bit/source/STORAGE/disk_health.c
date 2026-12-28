/**
 *  파일 : STORAGE/disk_health.c
 *
 *  전체 기능 : 디스크가 스스로 남긴 상태 기록(SATA의 SMART, NVMe의 Health Log)으로 건강 상태를 판단한다
 *    읽기만 한다. IDE와 USB 디스크는 기록을 읽지 않으므로 "알 수 없음"이다
 *    SMART 항목의 뜻은 제조사마다 조금씩 달라서, 뜻이 널리 같은 항목만 쓴다
 */
#include "disk_health.h"
#include "ahci.h"
#include "nvme.h"
#include "../Utility.h"

/**
 *  SATA 디스크의 SMART 값으로 판단하기
 *
 *  입력   : v (const BYTE*) - 상태 값 512바이트. 2바이트 뒤부터 12바이트씩 30개: 번호, 표시 2, 값, 최저 값, 원래 값 6, 예비
 *           limits (const BYTE*) - 기준 512바이트. 같은 배열로 번호와 기준
 *  출력   : out (DISKHEALTH*) - 상태 (ssd는 채워져 있어야 한다)
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisk() → VFS_GetDisk() → DiskHealth_Read() → from_smart()
 *  호출하는 곳 : DiskHealth_Read()
 */
static void from_smart(const BYTE* v, const BYTE* limits, DISKHEALTH* out)
{
    BOOL failing = FALSE;
    for (int i = 0; i < 30; i++)
    {
        const BYTE* a = v + 2 + i * 12;
        BYTE id = a[0], value = a[3], limit = 0;
        // [비트] 원래 값은 낮은 바이트부터 있다. 위쪽 2바이트에는 다른 것을 적는 디스크가 있어 아래 4바이트만 쓴다
        DWORD raw = (DWORD)a[5] | (DWORD)a[6] << 8 | (DWORD)a[7] << 16 | (DWORD)a[8] << 24;
        if (id == 0) continue;
        for (int k = 0; k < 30; k++)
            if (limits[2 + k * 12] == id) limit = limits[3 + k * 12];
        // [비트] 표시의 비트 0 = 이 값이 기준 아래면 곧 고장난다는 뜻이다. 0과 254, 255는 쓰지 않는 값이다
        if ((a[1] & 1) && limit != 0 && limit < 254 && value != 0 && value <= limit) failing = TRUE;
        if (id == 5) out->badSectors = raw;                                             // 대신 쓰는 섹터로 바꾼 수
        else if (id == 197 || id == 198) { if (raw > out->weakSectors) out->weakSectors = raw; }  // 읽지 못해 기다리는 섹터
        else if (id == 9) out->hours = raw & 0xFFFFFF;
        else if (id == 194 || (id == 190 && out->temperature < 0)) { if (a[5] > 0 && a[5] < 120) out->temperature = a[5]; }
        else if (out->ssd == 1 && out->lifeLeft < 0 && (id == 231 || id == 202 || id == 233 || id == 177) && value <= 100)
            out->lifeLeft = value;                                                      // SSD의 남은 수명
    }
    out->status = failing ? 3 : out->badSectors || out->weakSectors || (out->lifeLeft >= 0 && out->lifeLeft <= 10) ? 2 : 1;
}

/**
 *  NVMe 디스크의 상태 기록으로 판단하기
 *
 *  입력   : v (const BYTE*) - 상태 기록 512바이트
 *  출력   : out (DISKHEALTH*) - 상태
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisk() → VFS_GetDisk() → DiskHealth_Read() → from_nvme()
 *  호출하는 곳 : DiskHealth_Read()
 */
static void from_nvme(const BYTE* v, DISKHEALTH* out)
{
    // [비트] 온도는 절대 온도 2바이트
    int kelvin = v[1] | v[2] << 8;
    out->ssd = 1;
    if (kelvin > 273 && kelvin < 400) out->temperature = kelvin - 273;
    out->lifeLeft = v[5] >= 100 ? 0 : 100 - v[5];       // 쓴 수명(%)이며 100을 넘을 수 있다
    out->hours = *(const QWORD*)(v + 128);
    out->badSectors = *(const QWORD*)(v + 160);
    // [비트] 경고: 비트 0 = 예비 공간 부족, 1 = 온도, 2 = 믿을 수 없음, 3 = 읽기 전용이 됨, 4 = 전원 보호 고장
    if (v[0] & 0x0D) out->status = 3;
    else out->status = (v[0] & 0x12) || out->badSectors || out->lifeLeft <= 10 ? 2 : 1;
}

/**
 *  디스크의 건강 상태 읽기
 *
 *  입력   : dev (const BLOCKDEV*) - 디스크
 *  출력   : out (DISKHEALTH*) - 상태. 읽지 못하면 status가 0이다
 *  반환   : 없음
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_GetDisk() → VFS_GetDisk() → DiskHealth_Read()
 *  호출하는 곳 : VFS_GetDisk() (파일 시스템을 잠근 채로 부른다)
 *  호출하는 함수 : memset(), ahci_getSmart(), nvme_getHealth(), from_smart(), from_nvme()
 */
void DiskHealth_Read(const BLOCKDEV* dev, DISKHEALTH* out)
{
    BYTE v[512], limits[512];
    BOOL ssd = FALSE;
    memset(out, 0, sizeof(*out));
    out->temperature = out->lifeLeft = out->ssd = -1;
    out->hours = (QWORD)-1;
    if (dev->bus == BLOCKDEV_BUS_SATA)
    {
        BOOL ok = ahci_getSmart(dev->index, v, limits, &ssd);
        out->ssd = ssd ? 1 : 0;
        if (ok) from_smart(v, limits, out);
    }
    else if (dev->bus == BLOCKDEV_BUS_NVME && nvme_getHealth(dev->index, v))
        from_nvme(v, out);
}

/**
 *  파일 : HID/i2c_touchpad.c
 *
 *  전체 기능 : 노트북 터치패드가 연결되는 인텔 I2C 컨트롤러 찾기 (읽기만 한다)
 *    PCI에서 컨트롤러를 찾아 상태를 로그에 남긴다. 터치패드의 입력을 직접 읽지는 않는다
 *
 *  이 파일을 쓰는 곳 : Main.c
 */
/*
 * Laptop Touchpad Discovery & Safe Read-Only Probe (Intel LPSS Serial IO I2C / DesignWare I2C)
 * Scans PCI Serial Bus (0x0C:0x80) controllers, checks DesignWare I2C signature and
 * logs existing BIOS/UEFI TAR/STATUS/RESETS state alongside PS/2 controller status.
 */
#include "i2c_touchpad.h"
#include "../PCI.h"
#include "../Mouse.h"
#include "../Utility.h"
#include "../AssemblyUtility.h"
#include "../DebugLog.h"

static I2C_TPAD_CTRL gs_i2cCtrls[I2C_TPAD_MAX_CTRLS];
static int gs_i2cCtrlCount = 0;

/**
 *  I2C 컨트롤러의 32비트 레지스터 읽기
 *
 *  입력   : base (QWORD) - 컨트롤러의 메모리 주소
 *           off (DWORD) - 레지스터의 위치
 *  반환   : DWORD - 값
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → I2C_Touchpad_Init() → i2c_rd32()
 *  호출하는 곳 : I2C_Touchpad_Init()
 */
static inline DWORD i2c_rd32(QWORD base, DWORD off)
{
    return *(volatile DWORD*)(uintptr_t)(base + (QWORD)off);
}

/**
 *  인텔의 I2C 컨트롤러인가 (장치 종류나 장치 번호로 판단)
 *
 *  입력   : d (const pciDev_t*) - PCI 장치
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → I2C_Touchpad_Init() → is_serial_io_i2c()
 *  호출하는 곳 : I2C_Touchpad_Init()
 */
static BOOL is_serial_io_i2c(const pciDev_t* d)
{
    if (!d) return FALSE;
    if (d->classID == 0x0C && d->subclassID == 0x80)
        return TRUE;
    /* Common Intel Kaby Lake / Coffee Lake / Whiskey Lake Serial IO I2C IDs */
    if (d->vendorID == 0x8086)
    {
        WORD id = d->deviceID;
        if ((id >= 0x9D60 && id <= 0x9D63) ||
            (id >= 0xA160 && id <= 0xA163) ||
            (id >= 0x9DE8 && id <= 0x9DEB) ||
            (id >= 0x02E8 && id <= 0x02EB) ||
            (id >= 0xA368 && id <= 0xA36B))
            return TRUE;
    }
    return FALSE;
}

/**
 *  I2C 컨트롤러를 모두 찾아 상태를 로그에 남기기
 *
 *  입력   : 없음
 *  반환   : int - 찾은 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → I2C_Touchpad_Init()
 *  호출하는 곳 : BootDevices()
 *  호출하는 함수 : memset(), InPortByte, DebugLog_Write(), is_serial_io_i2c(), pci_configRead(), pci_configWrite_word(), pci_mapMMIO(), i2c_rd32()
 */
int I2C_Touchpad_Init(void)
{
    memset(gs_i2cCtrls, 0, sizeof(gs_i2cCtrls));
    gs_i2cCtrlCount = 0;

    BYTE ps2Stat = InPortByte(0x64);
    DebugLog_Write("TPAD", "PS2 port64=0x%X mouseDiag=[%u,%u,%u,%u]",
                   (DWORD)ps2Stat,
                   g_vdwMouseDiag[0], g_vdwMouseDiag[1],
                   g_vdwMouseDiag[2], g_vdwMouseDiag[3]);

    for (element* el = pci_devices.head; el != NULL && gs_i2cCtrlCount < I2C_TPAD_MAX_CTRLS; el = el->next)
    {
        pciDev_t* d = (pciDev_t*)el->data;
        if (!is_serial_io_i2c(d))
            continue;

        I2C_TPAD_CTRL* c = &gs_i2cCtrls[gs_i2cCtrlCount++];
        c->present  = TRUE;
        c->vendorId = d->vendorID;
        c->deviceId = d->deviceID;
        c->bus      = d->bus;
        c->device   = d->device;
        c->func     = d->func;
        c->irq      = d->irq;
        c->bar0Phys = (QWORD)d->bar[0].baseAddress;
        c->bar0Size = (QWORD)d->bar[0].memorySize;

        WORD cmd = (WORD)pci_configRead(d, PCI_COMMAND, 2);
        // [비트] 메모리 접근을 켠다
        cmd |= (WORD)PCI_CMD_MMIO;
        pci_configWrite_word(d, PCI_COMMAND, cmd);

        if (d->bar[0].memoryType == PCI_MMIO && c->bar0Phys != 0 && c->bar0Size >= 0x100ULL)
        {
            pci_mapMMIO((uintptr_t)c->bar0Phys, (size_t)c->bar0Size);
            c->dwCompType = i2c_rd32(c->bar0Phys, DW_IC_COMP_TYPE);
            c->dwCompVer  = i2c_rd32(c->bar0Phys, DW_IC_COMP_VERSION);
            c->dwEnable   = i2c_rd32(c->bar0Phys, DW_IC_ENABLE);
            c->dwStatus   = i2c_rd32(c->bar0Phys, DW_IC_STATUS);
            c->dwTar      = i2c_rd32(c->bar0Phys, DW_IC_TAR);
            if (c->bar0Size >= 0x208ULL)
                c->lpssResets = i2c_rd32(c->bar0Phys, LPSS_PRIV_RESETS);
            c->isDesignWare = (c->dwCompType == DW_IC_COMP_TYPE_VAL);
        }

        DebugLog_Write("TPAD", "I2C[%d] %X:%X bdf=%d:%d.%d irq=%u bar0=0x%Q sz=0x%Q DW=%d type=0x%X ver=0x%X en=0x%X st=0x%X tar=0x%X rst=0x%X",
                       gs_i2cCtrlCount - 1,
                       (DWORD)c->vendorId, (DWORD)c->deviceId,
                       (int)c->bus, (int)c->device, (int)c->func,
                       (DWORD)c->irq, c->bar0Phys, c->bar0Size,
                       (int)c->isDesignWare, c->dwCompType, c->dwCompVer,
                       c->dwEnable, c->dwStatus, c->dwTar, c->lpssResets);
    }

    if (gs_i2cCtrlCount == 0)
        DebugLog_Write("TPAD", "No PCI Serial IO I2C controllers found");

    return gs_i2cCtrlCount;
}

/**
 *  찾은 컨트롤러 수
 *
 *  입력   : 없음
 *  반환   : int - 수
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
int I2C_Touchpad_GetCtrlCount(void)
{
    return gs_i2cCtrlCount;
}

/**
 *  찾은 컨트롤러의 정보
 *
 *  입력   : idx (int) - 번호 (0부터)
 *  반환   : const I2C_TPAD_CTRL* - 정보, 없으면 NULL
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
const I2C_TPAD_CTRL* I2C_Touchpad_GetCtrl(int idx)
{
    if (idx < 0 || idx >= gs_i2cCtrlCount) return NULL;
    return &gs_i2cCtrls[idx];
}

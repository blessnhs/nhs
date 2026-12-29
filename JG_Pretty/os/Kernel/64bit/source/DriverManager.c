/**
 *  file    DriverManager.c
 *  brief   장치마다 맞는 드라이버를 찾아 시작한다 (플러그 앤 플레이 관리자)
 *
 *  순서: 장치의 하드웨어 ID를 만든다 -> 모든 디스크의 WinApps/Drivers/에 있는 .inf에서 가장 잘 맞는
 *  것을 고른다 -> .inf가 가리키는 .sys를 적재하고 AddDevice와 IRP_MN_START_DEVICE를 부른다.
 *  맞는 파일이 없거나 시작하지 못하면 커널에 들어 있는 드라이버를 쓴다.
 *
 *  디스크를 읽는 데 필요한 장치(USB 호스트, SATA, NVMe)는 드라이버 파일을 읽을 수 있기 전에
 *  pci_installDevices()가 커널 드라이버로 시작한다.
 */
/**
 *  파일 : DriverManager.c
 *
 *  전체 기능 : 장치마다 맞는 드라이버를 찾아 시작하는 플러그 앤 플레이 관리자. 드라이버 파일(.inf, .sys)을 넣기만 하면 커널을 다시 빌드하지 않아도 장치가 동작한다
 *    흐름: 부팅 → DriverManager_Boot()이 PCI 장치를 목록에 넣고 한 번 찾는다 → dm_task()가 계속 돌며 USB를 꽂고 뽑는 것, 새 디스크, 새 드라이버 파일, 앱의 설치 요청을 처리한다
 *    장치 하나 = DM_NODE 하나. 드라이버를 붙이는 일은 dm_bind()가 한다
 *
 *  이 파일을 쓰는 곳 : DriverKernel.c, WIN32/Win32API.c, DriverNdis.c, DriverNtos.c, Main.c, SettingsApp.c
 */

#include "DriverKernel.h"
#include "DriverGuard.h"
#include "DriverInf.h"
#include "DebugLog.h"
#include "DynamicMemory.h"
#include "Synchronization.h"
#include "Task.h"
#include "Utility.h"
#include "FS/vfs.h"
#include "AUDIO/ac97.h"
#include "AUDIO/hda.h"
#include "NETWORK/e1000.h"
#include "NETWORK/pcnet32.h"
#include "NETWORK/rtl8169.h"

#define DM_FOLDER           "WinApps/Drivers"
#define DM_MAX_NODES        128
#define DM_MAX_INFS         64
#define DM_MAX_FOLDERS      8
#define DM_MAX_CANDIDATES   6
#define DM_MAX_FILES        16
#define DM_WAIT_MS          10000       // USB로 부팅하면 드라이버 폴더가 있는 디스크가 늦게 나타난다
#define DM_REQUEST_MS       60000

#define DM_BUS_PCI          1
#define DM_BUS_USB          2

typedef struct
{
    const char* name;
    BYTE        classId, subclass;
    short       progIf;                 // -1: 모두
    WORD        vendor;                 // 0: 모두
    BOOL        early;                  // pci_installDevices()나 부트로더가 이미 시작했다
    BOOL        mayWait;                // 드라이버 폴더가 나타날 때까지 기다렸다가 시작해도 된다
    BOOL        ( *start )( pciDev_t* dev );
} DM_KERNEL_DRIVER;

typedef struct
{
    int             bus;
    pciDev_t*       pci;
    usb_device_t*   usb;                // 뽑히면 해제되므로 DriverManager_AcquireUsb()로만 쓴다
    int             usbSlot;
    INF_IDS         ids;
    char            hwId[ 64 ];
    const char*     kernelName;         // 동작 중인 커널 드라이버
    BOOL            kernelTried;
    DRIVER_IMAGE*   image;              // 동작 중인 드라이버 파일
    char*           params;             // INF가 정한 설정 (Inf_ReadParams)
    DEVICE_OBJECT   pdo;
    DRIVER_STATUS   status;
} DM_NODE;

typedef struct { char path[ 128 ]; char* text; } DM_INF;
typedef struct { DM_INF* inf; int count; } DM_INFS;
typedef struct { INF_MATCH match; const char* infPath; const char* infText; } DM_CANDIDATE;

typedef struct
{
    volatile int state;                 // 0 빈 칸, 1 작성 중, 2 요청, 3 완료
    int          op;                    // DRIVER_CONTROL_..., 0 = 설치 또는 다시 찾기
    char         path[ 128 ];           // 빈 문자열이면 다시 찾기만 한다
    char         message[ 256 ];
    BOOL         ok;
    QWORD        doneAt;
} DM_REQUEST;

static DM_NODE*      gs_nodes[ DM_MAX_NODES ];
static MUTEX_CREATE( gs_nodeLock );     // gs_nodes와 status (읽는 쪽은 앱의 태스크이다)
static DRIVER_OBJECT gs_busDriver;
static char          gs_folders[ DM_MAX_FOLDERS ][ 32 ];
static int           gs_folderCount;
static volatile BOOL gs_waiting = TRUE;
static volatile BOOL gs_bootBound;      // 부팅 때 있던 장치의 드라이버를 모두 시작해 보았다
static DWORD         gs_generation;     // 마지막으로 드라이버 폴더를 읽을 때의 디스크 목록
static DM_REQUEST    gs_requests[ 4 ];

/* ---------------------------------------------------------------------------
 * 커널에 들어 있는 드라이버
 * ------------------------------------------------------------------------- */
/**
 *  QEMU의 랜카드(pcnet) 드라이버 시작
 *
 *  입력   : dev (pciDev_t*) - PCI 장치
 *  반환   : BOOL - 시작했으면 TRUE. 한 대만 된다
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_pcnet32()
 *  등록된 표 : gs_kernelDrivers
 *  호출하는 함수 : pcnet32_acthandler()
 */
static BOOL dm_start_pcnet32( pciDev_t* dev )
{
    static BOOL started;                // 이 드라이버는 첫 번째 카드 하나만 다룬다
    if( started || dev->deviceID != 0x2000 ) return FALSE;
    started = TRUE;
    return pcnet32_acthandler( DEV_ACT_INIT, 0, 0 ) ? TRUE : FALSE;
}

/**
 *  Realtek 기가비트 랜카드 드라이버 시작
 *
 *  기능   : 번호가 비슷한 옛 카드(8139 등)는 다른 드라이버의 것이므로 받지 않는다
 *  입력   : dev (pciDev_t*) - PCI 장치
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_rtl8169()
 *  등록된 표 : gs_kernelDrivers
 *  호출하는 함수 : rtl8169_installDevice()
 */
static BOOL dm_start_rtl8169( pciDev_t* dev )
{
    // RTL8139 계열은 레지스터가 전혀 다르다
    if( dev->deviceID == 0x8139 || dev->deviceID == 0x8138 || dev->deviceID == 0x8129 ) return FALSE;
    return rtl8169_installDevice( dev );
}

/**
 *  소리 장치 드라이버를 시작하고 준비됐는지 확인
 *
 *  입력   : dev (pciDev_t*) - PCI 장치
 *           install (void ( * )( pciDev_t* )) - 드라이버의 시작 함수
 *           ready (BOOL ( * )( void )) - 준비됐는지 알려 주는 함수
 *  반환   : BOOL - 이 장치가 준비됐으면 TRUE. 이미 다른 장치를 쓰고 있으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → … → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_ac97() → dm_start_audio()
 *  호출하는 곳 : dm_start_ac97()
 */
static BOOL dm_start_audio( pciDev_t* dev, void ( *install )( pciDev_t* ), BOOL ( *ready )( void ) )
{
    if( ready() ) return FALSE;
    install( dev );
    return ready();
}
/**
 *  HD 오디오 드라이버 시작
 *
 *  입력   : dev (pciDev_t*) - PCI 장치
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_hda()
 *  등록된 표 : gs_kernelDrivers
 *  호출하는 함수 : HDA_InstallDevice()
 */
static BOOL dm_start_hda( pciDev_t* dev )  { return HDA_InstallDevice( dev ); }     // the graphics card has one too
/**
 *  AC97 오디오 드라이버 시작
 *
 *  입력   : dev (pciDev_t*) - PCI 장치
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_kernel_driver() → [gs_kernelDrivers] dm_start_ac97()
 *  등록된 표 : gs_kernelDrivers
 *  호출하는 함수 : dm_start_audio(), AC97_InstallDevice()(주소를 넘김), AC97_IsAvailable()(주소를 넘김)
 */
static BOOL dm_start_ac97( pciDev_t* dev ) { return dm_start_audio( dev, AC97_InstallDevice, AC97_IsAvailable ); }

static const DM_KERNEL_DRIVER gs_kernelDrivers[] = {
    { "xhci",       0x0C, 0x03, 0x30, 0,      TRUE,  FALSE, NULL },
    { "ehci",       0x0C, 0x03, 0x20, 0,      TRUE,  FALSE, NULL },
    { "ohci",       0x0C, 0x03, 0x10, 0,      TRUE,  FALSE, NULL },
    { "uhci",       0x0C, 0x03, 0x00, 0,      TRUE,  FALSE, NULL },
    { "ahci",       0x01, 0x06, -1,   0,      TRUE,  FALSE, NULL },
    { "nvme",       0x01, 0x08, -1,   0,      TRUE,  FALSE, NULL },
    { "ide_ata",    0x01, 0x01, -1,   0,      TRUE,  FALSE, NULL },
    { "pci_bridge", 0x06, 0xFF, -1,   0,      TRUE,  FALSE, NULL },
    { "uefi_gop",   0x03, 0xFF, -1,   0,      FALSE, FALSE, NULL },
    { "e1000",      0x02, 0x00, -1,   0x8086, FALSE, TRUE,  e1000_installDevice },
    { "rtl8169",    0x02, 0x00, -1,   0x10EC, FALSE, TRUE,  dm_start_rtl8169 },
    { "pcnet32",    0x02, 0x00, -1,   0x1022, FALSE, TRUE,  dm_start_pcnet32 },
    { "hda_audio",  0x04, 0x03, -1,   0,      FALSE, FALSE, dm_start_hda },
    { "ac97_audio", 0x04, 0x01, -1,   0,      FALSE, FALSE, dm_start_ac97 },
};

/**
 *  장치에 맞는 "커널에 들어 있는 드라이버" 찾기
 *
 *  기능   : 장치의 종류(class, subclass, interface)와 제조사를 표 gs_kernelDrivers와 비교한다
 *  입력   : node (const DM_NODE*) - 장치
 *  반환   : const DM_KERNEL_DRIVER* - 드라이버, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_bind_all() → dm_bind() → dm_kernel_driver()
 *  호출하는 곳 : dm_bind()
 */
static const DM_KERNEL_DRIVER* dm_kernel_driver( const DM_NODE* node )
{
    for( unsigned i = 0 ; node->pci && i < sizeof( gs_kernelDrivers ) / sizeof( gs_kernelDrivers[ 0 ] ) ; i++ )
    {
        const DM_KERNEL_DRIVER* k = &gs_kernelDrivers[ i ];
        if( k->classId == node->pci->classID && ( k->subclass == 0xFF || k->subclass == node->pci->subclassID ) &&
            ( k->progIf < 0 || k->progIf == node->pci->interfaceID ) && ( !k->vendor || k->vendor == node->pci->vendorID ) )
            return k;
    }
    return NULL;
}

/**
 *  USB 장치를 이미 맡고 있는 커널 드라이버의 이름
 *
 *  기능   : usb_setupDevice()가 장치를 연결할 때 이미 시작한 클래스 드라이버
 *  입력   : u (const usb_device_t*) - USB 장치
 *  반환   : const char* - 이름, 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_poll_usb() → dm_usb_kernel_driver()
 *  호출하는 곳 : dm_poll_usb()
 */
static const char* dm_usb_kernel_driver( const usb_device_t* u )
{
    const char* name = NULL;
    if( u->usbClass == 0x09 ) return "usb_hub";
    for( element* e = u->interfaces.head ; e ; e = e->next )
    {
        const struct usb_interfaceDescriptor* d = &( ( usb_interface_t* )e->data )->descriptor;
        if( d->interfaceClass == 0x08 && ( d->interfaceSubclass == 0x06 || d->interfaceSubclass == 0x04 ) ) return "usb_msd";
        if( d->interfaceClass == 0x0E ) return "usb_video";
        if( d->interfaceClass == 0x01 ) return "usb_audio";
        if( d->interfaceClass == 0x03 ) name = "usb_hid";
    }
    return name;
}

/* ---------------------------------------------------------------------------
 * 하드웨어 ID (Windows와 같은 형식과 순서)
 * ------------------------------------------------------------------------- */
/**
 *  하드웨어 ID를 하나 더 적을 자리
 *
 *  입력   : ids (INF_IDS*) - 하드웨어 ID의 목록
 *  반환   : char* - 자리 (여덟 개가 넘으면 마지막 자리를 다시 쓴다)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_pci_ids() → dm_add_hw()
 *  호출하는 곳 : dm_pci_ids(), dm_usb_ids()
 */
static char* dm_add_hw( INF_IDS* ids )     { return ids->hwCount < 8 ? ids->hw[ ids->hwCount++ ] : ids->hw[ 7 ]; }
/**
 *  호환 ID를 하나 더 적을 자리
 *
 *  입력   : ids (INF_IDS*) - 하드웨어 ID의 목록
 *  반환   : char* - 자리 (열여섯 개가 넘으면 마지막 자리를 다시 쓴다)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_pci_ids() → dm_add_compat()
 *  호출하는 곳 : dm_pci_ids(), dm_usb_class_ids()
 */
static char* dm_add_compat( INF_IDS* ids ) { return ids->compatCount < 16 ? ids->compat[ ids->compatCount++ ] : ids->compat[ 15 ]; }

/**
 *  PCI 장치의 하드웨어 ID 만들기
 *
 *  기능   : "PCI\VEN_10EC&DEV_8168&SUBSYS_…&REV_…"처럼 자세한 것부터 차례로 만든다
 *  입력   : node (DM_NODE*) - 장치. 이름과 ID를 채운다
 *  출력   : node (DM_NODE*) - 장치. 이름과 ID를 채운다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_pci_ids()
 *  호출하는 곳 : DriverManager_Boot()
 *  호출하는 함수 : pci_configRead(), sprintf(), dm_add_hw(), dm_add_compat()
 */
static void dm_pci_ids( DM_NODE* node )
{
    INF_IDS* ids = &node->ids;
    pciDev_t* d = node->pci;
    DWORD subsystem = pci_configRead( d, 0x2C, 4 );
    char cc[ 16 ];
    sprintf( node->hwId, "PCI\\VEN_%04X&DEV_%04X", ( DWORD )d->vendorID, ( DWORD )d->deviceID );
    sprintf( cc, "CC_%02X%02X%02X", ( DWORD )d->classID, ( DWORD )d->subclassID, ( DWORD )d->interfaceID );
    sprintf( dm_add_hw( ids ), "%s&SUBSYS_%08X&REV_%02X", node->hwId, subsystem, ( DWORD )d->revID );
    sprintf( dm_add_hw( ids ), "%s&SUBSYS_%08X", node->hwId, subsystem );
    sprintf( dm_add_hw( ids ), "%s&%s", node->hwId, cc );
    cc[ 7 ] = '\0';
    sprintf( dm_add_hw( ids ), "%s&%s", node->hwId, cc );
    sprintf( dm_add_compat( ids ), "%s&REV_%02X", node->hwId, ( DWORD )d->revID );
    sprintf( dm_add_compat( ids ), "%s", node->hwId );
    sprintf( dm_add_compat( ids ), "PCI\\VEN_%04X&%s%02X", ( DWORD )d->vendorID, cc, ( DWORD )d->interfaceID );
    sprintf( dm_add_compat( ids ), "PCI\\VEN_%04X&%s", ( DWORD )d->vendorID, cc );
    sprintf( dm_add_compat( ids ), "PCI\\VEN_%04X", ( DWORD )d->vendorID );
    sprintf( dm_add_compat( ids ), "PCI\\%s%02X", cc, ( DWORD )d->interfaceID );
    sprintf( dm_add_compat( ids ), "PCI\\%s", cc );
}

/**
 *  USB 장치의 종류로 호환 ID 세 개 만들기
 *
 *  입력   : ids (INF_IDS*) - ID 목록
 *           cls (BYTE) - 종류
 *           sub (BYTE) - 세부 종류
 *           protocol (BYTE) - 방식
 *  출력   : ids (INF_IDS*) - ID 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_poll_usb() → dm_usb_ids() → dm_usb_class_ids()
 *  호출하는 곳 : dm_usb_ids()
 *  호출하는 함수 : sprintf(), dm_add_compat()
 */
static void dm_usb_class_ids( INF_IDS* ids, BYTE cls, BYTE sub, BYTE protocol )
{
    if( ids->compatCount > 13 ) return;
    sprintf( dm_add_compat( ids ), "USB\\Class_%02X&SubClass_%02X&Prot_%02X", ( DWORD )cls, ( DWORD )sub, ( DWORD )protocol );
    sprintf( dm_add_compat( ids ), "USB\\Class_%02X&SubClass_%02X", ( DWORD )cls, ( DWORD )sub );
    sprintf( dm_add_compat( ids ), "USB\\Class_%02X", ( DWORD )cls );
}

/**
 *  USB 장치의 하드웨어 ID 만들기
 *
 *  기능   : "USB\VID_0BDA&PID_B812&REV_…"과 종류별 ID를 만든다. 묶음 장치는 인터페이스마다 만든다
 *  입력   : node (DM_NODE*) - 장치
 *           u (const usb_device_t*) - USB 장치
 *  출력   : node (DM_NODE*) - 장치
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_poll_usb() → dm_usb_ids()
 *  호출하는 곳 : dm_poll_usb()
 *  호출하는 함수 : sprintf(), dm_add_hw(), dm_usb_class_ids()
 */
static void dm_usb_ids( DM_NODE* node, const usb_device_t* u )
{
    INF_IDS* ids = &node->ids;
    sprintf( node->hwId, "USB\\VID_%04X&PID_%04X", ( DWORD )u->vendor, ( DWORD )u->product );
    sprintf( dm_add_hw( ids ), "%s&REV_%04X", node->hwId, ( DWORD )u->releaseNumber );
    sprintf( dm_add_hw( ids ), "%s", node->hwId );
    if( u->usbClass != 0 && u->usbClass != 0xEF ) dm_usb_class_ids( ids, u->usbClass, u->usbSubclass, u->usbProtocol );
    for( element* e = u->interfaces.head ; e ; e = e->next )
    {
        const struct usb_interfaceDescriptor* d = &( ( usb_interface_t* )e->data )->descriptor;
        if( d->alternateSetting != 0 ) continue;
        if( ids->hwCount < 8 )
            sprintf( dm_add_hw( ids ), "%s&MI_%02X", node->hwId, ( DWORD )d->interfaceNumber );
        dm_usb_class_ids( ids, d->interfaceClass, d->interfaceSubclass, d->interfaceProtocol );
    }
}

/* ---------------------------------------------------------------------------
 * INF 파일 목록
 * ------------------------------------------------------------------------- */
/**
 *  파일 이름의 확장자 확인 (대소문자를 가리지 않는다)
 *
 *  입력   : name (const char*) - 파일 이름
 *           extension (const char*) - 확장자 (".inf")
 *  반환   : BOOL - 맞으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_load_infs() → dm_load_folder() → dm_has_extension()
 *  호출하는 곳 : dm_load_folder(), dm_install()
 *  호출하는 함수 : strlen(), Inf_CompareText()
 */
static BOOL dm_has_extension( const char* name, const char* extension )
{
    int n = ( int )strlen( name ), e = ( int )strlen( extension );
    return ( n > e && Inf_CompareText( name + n - e, extension ) == 0 ) ? TRUE : FALSE;
}

/**
 *  파일 전체를 메모리로 읽기
 *
 *  기능   : 파일 전체를 읽는다. FreeMemory()로 해제한다
 *  입력   : path (const char*) - 경로
 *           limit (QWORD) - 최대 크기
 *  출력   : size (QWORD*) - 파일의 크기
 *  반환   : BYTE* - 내용 (FreeMemory로 해제), 실패하면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_load_infs() → dm_load_folder() → dm_read_file()
 *  호출하는 곳 : dm_load_folder(), dm_copy_file(), dm_install()
 *  호출하는 함수 : VFS_GetFileSize(), AllocateMemory(), VFS_ReadFile(), FreeMemory()
 */
static BYTE* dm_read_file( const char* path, QWORD limit, QWORD* size )
{
    QWORD read = 0;
    *size = VFS_GetFileSize( path );
    if( *size == 0 || *size > limit ) return NULL;
    BYTE* data = ( BYTE* )AllocateMemory( *size );
    if( data && ( !VFS_ReadFile( path, data, *size, &read ) || read != *size ) )
    {
        FreeMemory( data );
        data = NULL;
    }
    return data;
}

/**
 *  폴더 안의 INF 파일을 모두 읽기
 *
 *  기능   : 폴더의 INF를 읽는다. 드라이버를 폴더째 넣을 수 있게 하위 폴더도 두 단계까지 본다
 *  입력   : infs (DM_INFS*) - INF 목록에 더한다
 *           folder (const char*) - 폴더의 경로
 *           entries (VFS_DIRENTRY*) - 폴더 목록을 받을 임시 메모리
 *           maxEntries (int) - 임시 메모리의 칸 수
 *           depth (int) - 하위 폴더를 몇 단계까지 볼지
 *  출력   : infs (DM_INFS*) - INF 목록에 더한다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_load_infs() → dm_load_folder()
 *  호출하는 곳 : dm_load_infs()
 *  호출하는 함수 : VFS_ListDir(), dm_has_extension(), strlen(), sprintf(), dm_read_file(), Inf_LoadText(), FreeMemory(), AllocateMemory()
 */
static void dm_load_folder( DM_INFS* infs, const char* folder, VFS_DIRENTRY* entries, int maxEntries, int depth )
{
    int count = VFS_ListDir( folder, entries, maxEntries );
    for( int i = 0 ; i < count && infs->count < DM_MAX_INFS ; i++ )
    {
        DM_INF* inf = &infs->inf[ infs->count ];
        if( entries[ i ].isDir || !dm_has_extension( entries[ i ].name, ".inf" ) ||
            strlen( folder ) + strlen( entries[ i ].name ) + 2 > sizeof( inf->path ) ) continue;
        sprintf( inf->path, "%s/%s", folder, entries[ i ].name );
        QWORD size;
        BYTE* raw = dm_read_file( inf->path, INF_MAX_FILESIZE, &size );
        if( !raw ) continue;
        inf->text = Inf_LoadText( raw, ( DWORD )size );
        FreeMemory( raw );
        if( inf->text ) infs->count++;
    }
    if( depth <= 0 || count <= 0 ) return;
    // entries는 하위 폴더가 다시 쓰므로 이름을 먼저 옮겨 둔다
    const int maxFolders = 64;
    char* names = ( char* )AllocateMemory( maxFolders * 128 );
    int folders = 0;
    for( int i = 0 ; names && i < count && folders < maxFolders ; i++ )
        if( entries[ i ].isDir && entries[ i ].name[ 0 ] != '.' && strlen( folder ) + strlen( entries[ i ].name ) + 2 <= 96 )
            sprintf( names + 128 * folders++, "%s/%s", folder, entries[ i ].name );
    for( int i = 0 ; i < folders ; i++ )
        dm_load_folder( infs, names + 128 * i, entries, maxEntries, depth - 1 );
    if( names ) FreeMemory( names );
}

/**
 *  모든 디스크의 WinApps/Drivers 폴더에서 INF 읽기
 *
 *  입력   : 없음
 *  출력   : infs (DM_INFS*) - 읽은 목록. 찾은 폴더는 gs_folders에 적는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_load_infs()
 *  호출하는 곳 : dm_scan(), dm_update(), dm_install()
 *  호출하는 함수 : VFS_CopyVolumeSnapshot(), AllocateMemory(), sprintf(), VFS_IsDirectory(), dm_load_folder(), FreeMemory()
 */
static void dm_load_infs( DM_INFS* infs )
{
    VFS_VOLUME_INFO volumes[ VFS_MAX_VOLUMES ];
    int volumeCount = VFS_CopyVolumeSnapshot( volumes );
    const int maxEntries = 4096;
    VFS_DIRENTRY* entries = ( VFS_DIRENTRY* )AllocateMemory( sizeof( VFS_DIRENTRY ) * maxEntries );
    infs->count = 0;
    infs->inf = ( DM_INF* )AllocateMemory( sizeof( DM_INF ) * DM_MAX_INFS );
    gs_folderCount = 0;
    for( int v = 0 ; entries && infs->inf && v < volumeCount && gs_folderCount < DM_MAX_FOLDERS ; v++ )
    {
        char* folder = gs_folders[ gs_folderCount ];
        sprintf( folder, "%c:/%s", volumes[ v ].letter, DM_FOLDER );
        if( !VFS_IsDirectory( folder ) ) continue;
        gs_folderCount++;
        dm_load_folder( infs, folder, entries, maxEntries, 2 );
    }
    if( entries ) FreeMemory( entries );
}

/**
 *  INF 목록 해제
 *
 *  입력   : infs (DM_INFS*) - 읽어 둔 INF 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_free_infs()
 *  호출하는 곳 : dm_scan(), dm_update(), dm_install()
 *  호출하는 함수 : FreeMemory()
 */
static void dm_free_infs( DM_INFS* infs )
{
    for( int i = 0 ; i < infs->count ; i++ ) FreeMemory( infs->inf[ i ].text );
    if( infs->inf ) FreeMemory( infs->inf );
    infs->inf = NULL;
    infs->count = 0;
}

/**
 *  장치에 맞는 INF를 잘 맞는 순서로 늘어놓기
 *
 *  기능   : 장치에 맞는 INF를 잘 맞는 순서로 늘어놓는다
 *           순서: 하드웨어 ID가 자세히 맞는 것 → 날짜가 새로운 것 → 버전이 높은 것
 *  입력   : node (const DM_NODE*) - 장치
 *           infs (const DM_INFS*) - 읽어 둔 INF 목록
 *  출력   : list (DM_CANDIDATE*) - 후보 (최대 6개)
 *  반환   : int - 후보의 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_update() → dm_candidates()
 *  호출하는 곳 : dm_bind(), dm_update()
 *  호출하는 함수 : Inf_Match()
 */
static int dm_candidates( const DM_NODE* node, const DM_INFS* infs, DM_CANDIDATE* list )
{
    int count = 0;
    DM_CANDIDATE c;
    for( int i = 0 ; i < infs->count ; i++ )
    {
        if( !Inf_Match( infs->inf[ i ].text, &node->ids, &c.match ) ) continue;
        c.infPath = infs->inf[ i ].path;
        c.infText = infs->inf[ i ].text;
        int at = count;
        while( at > 0 )
        {
            const INF_MATCH* p = &list[ at - 1 ].match;
            if( p->rank < c.match.rank || ( p->rank == c.match.rank && ( p->date > c.match.date ||
                ( p->date == c.match.date && p->version >= c.match.version ) ) ) )
                break;
            at--;
        }
        if( at >= DM_MAX_CANDIDATES ) continue;
        if( count < DM_MAX_CANDIDATES ) count++;
        for( int k = count - 1 ; k > at ; k-- ) list[ k ] = list[ k - 1 ];
        list[ at ] = c;
    }
    return count;
}

/**
 *  INF와 같은 폴더에 있는 .sys의 경로 만들기
 *
 *  입력   : c (const DM_CANDIDATE*) - 후보 하나 (INF와 맞은 결과)
 *           capacity (int) - 받을 곳의 크기
 *  출력   : out (char*) - 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_update() → dm_sys_path()
 *  호출하는 곳 : dm_start_file(), dm_update()
 *  호출하는 함수 : Inf_CopyText()
 */
static void dm_sys_path( const DM_CANDIDATE* c, char* out, int capacity )
{
    int slash = 0;
    Inf_CopyText( out, c->infPath, capacity );
    for( int i = 0 ; out[ i ] ; i++ )
        if( out[ i ] == '/' ) slash = i + 1;
    Inf_CopyText( out + slash, c->match.sysName, capacity - slash );
}

/* ---------------------------------------------------------------------------
 * 버스 드라이버: 장치 스택의 맨 아래
 * ------------------------------------------------------------------------- */
/**
 *  장치 객체가 속한 장치 찾기
 *
 *  기능   : 구조체 안의 위치를 빼면 장치의 시작 주소가 된다
 *  입력   : pdo (const DEVICE_OBJECT*) - 장치 객체 (버스 드라이버가 만든 맨 아래 객체)
 *  반환   : DM_NODE* - 장치, 우리 버스 드라이버의 객체가 아니면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoGetDeviceProperty() → DriverManager_GetPci() → dm_node_from_pdo()
 *           또는 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_node_from_pdo()
 *  호출하는 곳 : DriverManager_ConfigSpace(), dm_bus_dispatch(), DriverManager_GetPci(), DriverManager_GetParams(), DriverManager_AcquireUsb()
 */
static DM_NODE* dm_node_from_pdo( const DEVICE_OBJECT* pdo )
{
    if( !pdo || pdo->DriverObject != &gs_busDriver ) return NULL;
    return ( DM_NODE* )( ( BYTE* )pdo - offsetof( DM_NODE, pdo ) );
}

/* BUS_INTERFACE_STANDARD: 드라이버가 인터럽트 안에서도 PCI 설정 공간을 읽고 쓸 수 있게 한다 */
static const BYTE gs_busInterfaceGuid[ 16 ] =
    { 0x80, 0x82, 0x6B, 0x49, 0x25, 0x6F, 0xD0, 0x11, 0xBE, 0xAF, 0x08, 0x00, 0x2B, 0xE2, 0x09, 0x2F };

typedef struct
{
    USHORT Size, Version;
    PVOID  Context;
    void    ( NTAPI *Reference )( PVOID context );
    void    ( NTAPI *Dereference )( PVOID context );
    BOOLEAN ( NTAPI *TranslateBusAddress )( PVOID context, PHYSICAL_ADDRESS address, ULONG length, ULONG* space, PHYSICAL_ADDRESS* out );
    PVOID   ( NTAPI *GetDmaAdapter )( PVOID context, PVOID description, ULONG* registers );
    ULONG   ( NTAPI *SetBusData )( PVOID context, ULONG type, PVOID buffer, ULONG offset, ULONG length );
    ULONG   ( NTAPI *GetBusData )( PVOID context, ULONG type, PVOID buffer, ULONG offset, ULONG length );
} DM_BUS_INTERFACE;

/**
 *  PCI 설정 공간 읽기와 쓰기
 *
 *  기능   : 4바이트, 2바이트, 1바이트 가운데 주소에 맞는 크기로 나누어 다룬다
 *  입력   : pdo (const DEVICE_OBJECT*) - 장치 객체 (버스 드라이버가 만든 맨 아래 객체)
 *           offset (ULONG) - 설정 공간의 위치 (0~255)
 *           buffer (PVOID) - 읽은 값을 받을 곳 또는 쓸 값
 *           length (ULONG) - 바이트 수
 *           write (BOOL) - TRUE면 쓰기
 *  출력   : buffer (PVOID) - 읽은 값을 받을 곳 또는 쓸 값
 *  반환   : ULONG - 다룬 바이트 수, 장치가 없으면 0
 *  콜스택 : 드라이버(.sys) → [gs_exports] nd_NdisMGetBusData() → DriverManager_ConfigSpace()
 *           또는 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_query_interface() → (콜백) dm_interface_set() → DriverManager_ConfigSpace()
 *  호출하는 곳 : dm_interface_set(), dm_interface_get(), nd_NdisMGetBusData(), nd_NdisMSetBusData()
 *  호출하는 함수 : dm_node_from_pdo(), memcpy(), pci_configWrite_dword(), pci_configWrite_word(), pci_configWrite_byte(), pci_configRead()
 */
ULONG DriverManager_ConfigSpace( const DEVICE_OBJECT* pdo, ULONG offset, PVOID buffer, ULONG length, BOOL write )
{
    DM_NODE* node = dm_node_from_pdo( pdo );
    BYTE* data = ( BYTE* )buffer;
    if( !node || !node->pci || offset >= 256 ) return 0;
    length = MIN( length, 256 - offset );
    // 맞는 곳은 한 번에 읽고 쓴다: 바이트로 나누어 쓰면 값이 달라지는 레지스터가 있다
    for( ULONG done = 0 ; done < length ; )
    {
        ULONG at = offset + done, left = length - done;
        // [비트] 주소가 4의 배수면 4바이트, 2의 배수면 2바이트, 아니면 1바이트씩
        ULONG size = ( !( at & 3 ) && left >= 4 ) ? 4 : ( !( at & 1 ) && left >= 2 ) ? 2 : 1;
        DWORD value = 0;
        if( write )
        {
            memcpy( &value, data + done, ( int )size );
            if( size == 4 ) pci_configWrite_dword( node->pci, ( uint8_t )at, value );
            else if( size == 2 ) pci_configWrite_word( node->pci, ( uint8_t )at, ( uint16_t )value );
            else pci_configWrite_byte( node->pci, ( uint8_t )at, ( uint8_t )value );
        }
        else
        {
            value = pci_configRead( node->pci, ( uint8_t )at, ( uint8_t )size );
            memcpy( data + done, &value, ( int )size );
        }
        done += size;
    }
    return length;
}

/**
 *  버스 인터페이스의 사용 수 (세지 않는다)
 *
 *  입력   : context (PVOID) - 쓰지 않거나 장치 객체
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_query_interface() → (콜백) dm_interface_reference()
 *  호출하는 곳 : dm_query_interface()(주소를 넘김)
 */
static void NTAPI dm_interface_reference( PVOID context ) { ( void )context; }
/**
 *  버스의 주소를 메모리 주소로 바꾸기 (같은 값이다)
 *
 *  입력   : context (PVOID) - 쓰지 않거나 장치 객체
 *           address (PHYSICAL_ADDRESS) - 버스의 주소
 *           length (ULONG) - 바이트 수
 *           space (ULONG*) - 쓰지 않는다
 *  출력   : out (PHYSICAL_ADDRESS*) - 메모리 주소
 *  반환   : BOOLEAN - 항상 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_query_interface() → (콜백) dm_interface_translate()
 *  호출하는 곳 : dm_query_interface()(주소를 넘김)
 */
static BOOLEAN NTAPI dm_interface_translate( PVOID context, PHYSICAL_ADDRESS address, ULONG length, ULONG* space, PHYSICAL_ADDRESS* out )
{
    ( void )context; ( void )length; ( void )space;
    *out = address;
    return TRUE;
}
/**
 *  DMA에 쓸 어댑터 객체 얻기
 *
 *  입력   : context (PVOID) - 쓰지 않거나 장치 객체
 *           description (PVOID) - 장치의 DMA 능력
 *  출력   : registers (ULONG*) - 한 번에 쓸 수 있는 조각의 수
 *  반환   : PVOID - 어댑터 객체
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_query_interface() → (콜백) dm_interface_dma()
 *  호출하는 곳 : dm_query_interface()(주소를 넘김)
 *  호출하는 함수 : DriverNtos_GetDmaAdapter()
 */
static PVOID NTAPI dm_interface_dma( PVOID context, PVOID description, ULONG* registers )
{
    return DriverNtos_GetDmaAdapter( ( DEVICE_OBJECT* )context, description, registers );
}
/**
 *  드라이버가 설정 공간에 쓰기
 *
 *  입력   : context (PVOID) - 쓰지 않거나 장치 객체
 *           type (ULONG) - 버스의 종류 (0만 받는다)
 *           buffer (PVOID) - 자료
 *           offset (ULONG) - 설정 공간의 위치 (0~255)
 *           length (ULONG) - 바이트 수
 *  반환   : ULONG - 쓴 바이트 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_query_interface() → (콜백) dm_interface_set()
 *  호출하는 곳 : dm_query_interface()(주소를 넘김)
 *  호출하는 함수 : DriverManager_ConfigSpace()
 */
static ULONG NTAPI dm_interface_set( PVOID context, ULONG type, PVOID buffer, ULONG offset, ULONG length )
{
    return type ? 0 : DriverManager_ConfigSpace( ( DEVICE_OBJECT* )context, offset, buffer, length, TRUE );
}
/**
 *  드라이버가 설정 공간을 읽기
 *
 *  입력   : context (PVOID) - 쓰지 않거나 장치 객체
 *           type (ULONG) - 버스의 종류 (0만 받는다)
 *           offset (ULONG) - 설정 공간의 위치 (0~255)
 *           length (ULONG) - 바이트 수
 *  출력   : buffer (PVOID) - 읽은 값
 *  반환   : ULONG - 읽은 바이트 수
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_query_interface() → (콜백) dm_interface_get()
 *  호출하는 곳 : dm_query_interface()(주소를 넘김)
 *  호출하는 함수 : DriverManager_ConfigSpace()
 */
static ULONG NTAPI dm_interface_get( PVOID context, ULONG type, PVOID buffer, ULONG offset, ULONG length )
{
    return type ? 0 : DriverManager_ConfigSpace( ( DEVICE_OBJECT* )context, offset, buffer, length, FALSE );
}

/**
 *  드라이버에게 버스 인터페이스(함수 표) 주기
 *
 *  입력   : node (DM_NODE*) - 장치
 *           s (const IO_STACK_LOCATION*) - 요청의 매개변수 (받을 구조체와 크기)
 *  반환   : NTSTATUS - 성공이면 STATUS_SUCCESS
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch() → dm_query_interface()
 *  호출하는 곳 : dm_bus_dispatch()
 *  호출하는 함수 : memcmp(), dm_interface_reference()(주소를 넘김), dm_interface_translate()(주소를 넘김), dm_interface_dma()(주소를 넘김), dm_interface_set()(주소를 넘김), dm_interface_get()(주소를 넘김)
 */
static NTSTATUS dm_query_interface( DM_NODE* node, const IO_STACK_LOCATION* s )
{
    USHORT size = ( USHORT )( QWORD )s->Parameters.Others.Argument2;
    DM_BUS_INTERFACE* bus = ( DM_BUS_INTERFACE* )s->Parameters.Others.Argument3;
    if( !node->pci || memcmp( s->Parameters.Others.Argument1, gs_busInterfaceGuid, 16 ) != 0 ) return STATUS_NOT_SUPPORTED;
    if( !bus || size < sizeof( DM_BUS_INTERFACE ) ) return STATUS_INVALID_PARAMETER;
    bus->Size = sizeof( DM_BUS_INTERFACE );
    bus->Version = 1;
    bus->Context = &node->pdo;
    bus->Reference = dm_interface_reference;
    bus->Dereference = dm_interface_reference;
    bus->TranslateBusAddress = dm_interface_translate;
    bus->GetDmaAdapter = dm_interface_dma;
    bus->SetBusData = dm_interface_set;
    bus->GetBusData = dm_interface_get;
    return STATUS_SUCCESS;
}

/**
 *  버스 드라이버의 요청 처리: 장치 스택의 맨 아래에서 요청을 끝낸다
 *
 *  기능   : 시작, 제거, 전원 요청은 받아들이고, 설정 공간의 읽기와 쓰기를 해 준다
 *  입력   : device (DEVICE_OBJECT*) - 장치 객체
 *           irp (IRP*) - 요청
 *  반환   : NTSTATUS - 처리 결과
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (콜백) dm_bus_dispatch()
 *  호출하는 곳 : DriverManager_Boot()(주소를 넘김)
 *  호출하는 함수 : dm_node_from_pdo(), dm_query_interface(), pci_configRead(), pci_configWrite_byte(), DriverKernel_CompleteRequest()
 */
static NTSTATUS NTAPI dm_bus_dispatch( DEVICE_OBJECT* device, IRP* irp )
{
    IO_STACK_LOCATION* s = IoGetCurrentIrpStackLocation( irp );
    DM_NODE* node = dm_node_from_pdo( device );
    NTSTATUS status = irp->IoStatus.u.Status;
    if( s->MajorFunction == IRP_MJ_POWER ) status = STATUS_SUCCESS;
    else if( s->MajorFunction == IRP_MJ_PNP )
        switch( s->MinorFunction )
        {
        case IRP_MN_START_DEVICE:       case IRP_MN_QUERY_REMOVE_DEVICE: case IRP_MN_REMOVE_DEVICE:
        case IRP_MN_CANCEL_REMOVE_DEVICE: case IRP_MN_STOP_DEVICE:       case IRP_MN_QUERY_STOP_DEVICE:
        case IRP_MN_CANCEL_STOP_DEVICE: case IRP_MN_SURPRISE_REMOVAL:   case IRP_MN_QUERY_CAPABILITIES:
            status = STATUS_SUCCESS;
            break;
        case IRP_MN_QUERY_INTERFACE:
            status = dm_query_interface( node, s );
            break;
        case IRP_MN_READ_CONFIG:
        case IRP_MN_WRITE_CONFIG:
        {
            BYTE* data = ( BYTE* )s->Parameters.ReadWriteConfig.Buffer;
            ULONG offset = ( ULONG )s->Parameters.ReadWriteConfig.Offset, length = ( ULONG )s->Parameters.ReadWriteConfig.Length;
            if( !node->pci || offset > 256 || length > 256 - offset ) { status = STATUS_INVALID_PARAMETER; break; }
            for( ULONG i = 0 ; i < length ; i++ )
                if( s->MinorFunction == IRP_MN_READ_CONFIG ) data[ i ] = ( BYTE )pci_configRead( node->pci, ( uint8_t )( offset + i ), 1 );
                else pci_configWrite_byte( node->pci, ( uint8_t )( offset + i ), data[ i ] );
            irp->IoStatus.Information = length;
            status = STATUS_SUCCESS;
            break;
        }
        }
    DriverKernel_CompleteRequest( irp, status );
    return status;
}

/**
 *  장치 객체의 PCI 장치
 *
 *  입력   : pdo (const DEVICE_OBJECT*) - 장치 객체 (버스 드라이버가 만든 맨 아래 객체)
 *  반환   : const pciDev_t* - PCI 장치, 아니면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_ntExports] dk_IoGetDeviceProperty() → DriverManager_GetPci()
 *  호출하는 곳 : dk_IoGetDeviceProperty(), nd_NdisMRegisterInterruptEx(), dk_IoConnectInterruptEx()
 *  호출하는 함수 : dm_node_from_pdo()
 */
const pciDev_t* DriverManager_GetPci( const DEVICE_OBJECT* pdo )
{
    DM_NODE* node = dm_node_from_pdo( pdo );
    return node ? node->pci : NULL;
}

/**
 *  장치의 설정 (INF의 AddReg)
 *
 *  입력   : pdo (const DEVICE_OBJECT*) - 장치 객체 (버스 드라이버가 만든 맨 아래 객체)
 *  반환   : const char* - "이름\0종류\0값\0"이 이어진 자료, 없으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_exports] dk_IoOpenDeviceRegistryKey() → DriverManager_GetParams()
 *  호출하는 곳 : nd_open_config(), dk_IoOpenDeviceRegistryKey()
 *  호출하는 함수 : dm_node_from_pdo()
 */
const char* DriverManager_GetParams( const DEVICE_OBJECT* pdo )
{
    DM_NODE* node = dm_node_from_pdo( pdo );
    return node ? node->params : NULL;
}

/**
 *  장치 객체의 USB 장치를 빌리기
 *
 *  기능   : 빌린 동안에는 장치를 뽑아도 메모리가 사라지지 않는다
 *  입력   : pdo (const DEVICE_OBJECT*) - 장치 객체 (버스 드라이버가 만든 맨 아래 객체)
 *  반환   : usb_device_t* - USB 장치 (usb_releaseDevice로 돌려준다), 뽑혔으면 NULL
 *  콜스택 : 드라이버(.sys) → [gs_jgExports] dk_JgUsbGetDevice() → DriverManager_AcquireUsb()
 *  호출하는 곳 : dk_JgUsbGetDevice(), dk_JgUsbGetEndpoint(), dk_JgUsbControl(), dk_JgUsbBulk()
 *  호출하는 함수 : dm_node_from_pdo(), usb_acquireDevice(), usb_releaseDevice()
 */
usb_device_t* DriverManager_AcquireUsb( const DEVICE_OBJECT* pdo )
{
    DM_NODE* node = dm_node_from_pdo( pdo );
    if( !node || node->bus != DM_BUS_USB ) return NULL;
    usb_device_t* u = usb_acquireDevice( node->usbSlot );
    if( u && u != node->usb )                           // 같은 자리에 다른 장치가 꽂혔다
    {
        usb_releaseDevice( u );
        return NULL;
    }
    return u;
}

/* ---------------------------------------------------------------------------
 * 드라이버 파일의 시작과 제거
 * ------------------------------------------------------------------------- */
/**
 *  PCI 장치를 켜거나 끄기
 *
 *  기능   : 켤 때는 절전 상태(D3)에서 깨운다
 *  입력   : d (pciDev_t*) - PCI 장치
 *           enable (BOOL) - TRUE면 켜기
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_update() → dm_stop_file() → dm_pci_enable()
 *  호출하는 곳 : dm_stop_file(), dm_start_file()
 *  호출하는 함수 : pci_getExtendedCapability(), pci_configRead(), pci_configWrite_word(), Sleep()
 */
static void dm_pci_enable( pciDev_t* d, BOOL enable )
{
    uint8_t power = 0;
    if( enable && pci_getExtendedCapability( d, 0x01, &power ) )
    {
        WORD state = ( WORD )pci_configRead( d, ( uint8_t )( power + 4 ), 2 );
        // [비트] 비트 1~0 = 전원 상태. 0(D0)이 아니면 잠든 상태다
        if( state & 3 )                                 // 절전 상태(D3)에서 깨운다
        {
            // [비트] 비트 1~0을 0으로 하여 깨운다
            pci_configWrite_word( d, ( uint8_t )( power + 4 ), ( uint16_t )( state & ~3 ) );
            Sleep( 10 );
        }
    }
    WORD command = ( WORD )pci_configRead( d, PCI_COMMAND, 2 );
    // [비트] 포트, 메모리, DMA를 켜고, 인터럽트 막기는 끈다
    if( enable ) command = ( WORD )( ( command | PCI_CMD_IO | PCI_CMD_MMIO | PCI_CMD_BUSMASTER ) & ~PCI_CMD_INTERRUPTDISABLE );
    // [비트] DMA만 끈다
    else         command = ( WORD )( command & ~PCI_CMD_BUSMASTER );    // 해제한 메모리에 쓰지 못하게 한다
    pci_configWrite_word( d, PCI_COMMAND, command );
}

/**
 *  장치가 쓰는 주소와 인터럽트의 목록 만들기 (드라이버에게 준다)
 *
 *  입력   : d (const pciDev_t*) - PCI 장치
 *  출력   : list (CM_RESOURCE_LIST*) - 자원 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → dm_scan() → dm_bind_all() → dm_bind() → dm_start_file() → dm_pci_resources()
 *  호출하는 곳 : dm_start_file()
 *  호출하는 함수 : memset()
 */
static void dm_pci_resources( const pciDev_t* d, CM_RESOURCE_LIST* list )
{
    memset( list, 0, sizeof( *list ) );
    list->Count = 1;
    list->InterfaceType = 5;                            // PCIBus
    list->BusNumber = d->bus;
    list->Version = 1;
    list->Revision = 1;
    for( int i = 0 ; i < 6 ; i++ )
    {
        const pciBar_t* bar = &d->bar[ i ];
        if( bar->memoryType == PCI_INVALIDBAR || !bar->baseAddress ) continue;
        CM_PARTIAL_RESOURCE_DESCRIPTOR* p = &list->Partial[ list->PartialCount++ ];
        p->Type = ( bar->memoryType == PCI_IO ) ? CmResourceTypePort : CmResourceTypeMemory;
        p->Flags = ( bar->memoryType == PCI_IO ) ? CM_RESOURCE_PORT_IO : 0;
        p->u.Memory.Start.QuadPart = ( LONGLONG )bar->baseAddress;
        p->u.Memory.Length = ( ULONG )bar->memorySize;
    }
    if( d->interruptPin && d->irq < 16 )
    {
        CM_PARTIAL_RESOURCE_DESCRIPTOR* p = &list->Partial[ list->PartialCount++ ];
        p->Type = CmResourceTypeInterrupt;
        p->ShareDisposition = 3;
        p->u.Interrupt.Level = d->irq;
        p->u.Interrupt.Vector = d->irq;
        p->u.Interrupt.Affinity = 1;
    }
}

/**
 *  장치를 드라이버 파일에서 떼어 내기
 *
 *  기능   : 장치를 드라이버에서 떼어 낸다. 드라이버가 장치 객체를 놓지 않으면 FALSE
 *  입력   : node (DM_NODE*) - 장치
 *           unplugged (BOOL) - TRUE면 이미 뽑힌 장치 (물어보지 않고 알린다)
 *  반환   : BOOL - 뗐으면 TRUE. 드라이버가 거절하거나 객체를 놓지 않으면 FALSE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_update() → dm_stop_file()
 *  호출하는 곳 : dm_start_file(), dm_remove_node(), dm_update()
 *  호출하는 함수 : DriverKernel_CallPnp(), dm_pci_enable(), DebugLog_Write(), DriverKernel_Release()
 */
static BOOL dm_stop_file( DM_NODE* node, BOOL unplugged )
{
    DRIVER_IMAGE* image = node->image;
    if( !image ) return TRUE;
    if( unplugged ) DriverKernel_CallPnp( &node->pdo, IRP_MN_SURPRISE_REMOVAL, NULL );
    else if( !NT_SUCCESS( DriverKernel_CallPnp( &node->pdo, IRP_MN_QUERY_REMOVE_DEVICE, NULL ) ) )
    {
        DriverKernel_CallPnp( &node->pdo, IRP_MN_CANCEL_REMOVE_DEVICE, NULL );
        return FALSE;
    }
    DriverKernel_CallPnp( &node->pdo, IRP_MN_REMOVE_DEVICE, NULL );
    if( node->pci ) dm_pci_enable( node->pci, FALSE );
    if( node->pdo.AttachedDevice )
    {
        DebugLog_Write( "DRIVER", "STUCK %s did not release %s", image->name, node->hwId );
        return FALSE;
    }
    node->image = NULL;
    if( image->users == 1 ) DriverGuard_Stopped( image->path );
    DriverKernel_Release( image );
    return TRUE;
}

static BOOL dm_run_file( DM_NODE* node, const DM_CANDIDATE* c, DRIVER_STATUS* status );

/**
 *  드라이버 파일로 장치 시작하기
 *
 *  기능   : 순서: .sys 적재 → AddDevice → PCI 장치 켜기 → IRP_MN_START_DEVICE. 실패하면 이유를 status에 적는다
 *  입력   : node (DM_NODE*) - 장치
 *           c (const DM_CANDIDATE*) - 후보 하나 (INF와 맞은 결과)
 *  출력   : status (DRIVER_STATUS*) - 문제 번호와 설명
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_bind_all() → dm_bind() → dm_start_file()
 *  호출하는 곳 : dm_bind()
 *  호출하는 함수 : dm_sys_path(), DriverKernel_Load(), sprintf(), DriverKernel_Release(), memset(), FreeMemory(), Inf_ReadParams(), DriverKernel_AddDevice(), dm_pci_enable(), dm_pci_resources() 외 2개
 */
static BOOL dm_start_file( DM_NODE* node, const DM_CANDIDATE* c, DRIVER_STATUS* status )
{
    dm_sys_path( c, status->sysPath, sizeof( status->sysPath ) );
    if( !DriverGuard_Begin( status->sysPath, status->detail, sizeof( status->detail ) ) )
    {
        status->problem = DRIVER_PROBLEM_DISABLED;
        return FALSE;
    }
    BOOL started = dm_run_file( node, c, status );
    DriverGuard_End( status->sysPath, started );
    return started;
}

/**
 *  드라이버 파일을 적재하고 장치를 시작하기
 *
 *  입력   : node (DM_NODE*) - 장치
 *           c (const DM_CANDIDATE*) - 고른 INF
 *           status (DRIVER_STATUS*) - sysPath가 채워져 있다
 *  출력   : status - 실패한 이유
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : … → dm_bind() → dm_start_file() → dm_run_file()
 *  호출하는 함수 : DriverKernel_Load(), DriverKernel_AddDevice(), DriverKernel_CallPnp(), dm_pci_enable(), dm_pci_resources(), dm_stop_file()
 */
static BOOL dm_run_file( DM_NODE* node, const DM_CANDIDATE* c, DRIVER_STATUS* status )
{
    CM_RESOURCE_LIST resources;
    DRIVER_IMAGE* image = DriverKernel_Load( status->sysPath, c->match.service, status );
    if( !image ) return FALSE;
    if( !image->extension.AddDevice )
    {
        status->problem = DRIVER_PROBLEM_ADD;
        sprintf( status->detail, "%s loads but has no AddDevice: it cannot run a device", c->match.sysName );
        DriverKernel_Release( image );
        return FALSE;
    }

    memset( &node->pdo, 0, sizeof( node->pdo ) );
    node->pdo.Type = 3;
    node->pdo.Size = sizeof( node->pdo );
    node->pdo.DriverObject = &gs_busDriver;
    node->pdo.DeviceType = FILE_DEVICE_UNKNOWN;
    node->pdo.StackSize = 1;
    if( node->params ) FreeMemory( node->params );
    node->params = Inf_ReadParams( c->infText, c->match.install );
    NTSTATUS result = DriverKernel_AddDevice( image, &node->pdo );
    if( !NT_SUCCESS( result ) || !node->pdo.AttachedDevice )
    {
        status->problem = DRIVER_PROBLEM_ADD;
        status->ntStatus = ( DWORD )result;
        sprintf( status->detail, "AddDevice failed (0x%X)", ( DWORD )result );
        DriverKernel_Release( image );
        return FALSE;
    }

    node->image = image;
    if( node->pci )
    {
        dm_pci_enable( node->pci, TRUE );
        dm_pci_resources( node->pci, &resources );
    }
    result = DriverKernel_CallPnp( &node->pdo, IRP_MN_START_DEVICE, node->pci ? &resources : NULL );
    if( !NT_SUCCESS( result ) )
    {
        status->problem = DRIVER_PROBLEM_START;
        status->ntStatus = ( DWORD )result;
        sprintf( status->detail, "%s could not start the device (0x%X)", c->match.sysName, ( DWORD )result );
        if( result != STATUS_IO_TIMEOUT ) dm_stop_file( node, FALSE );
        return FALSE;
    }
    return TRUE;
}

/* ---------------------------------------------------------------------------
 * 드라이버 고르기
 * ------------------------------------------------------------------------- */
/**
 *  후보의 이름, 제조사, 버전을 상태에 옮기기
 *
 *  입력   : c (const DM_CANDIDATE*) - 후보 하나 (INF와 맞은 결과)
 *  출력   : status (DRIVER_STATUS*) - 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_bind_all() → dm_bind() → dm_describe()
 *  호출하는 곳 : dm_bind()
 *  호출하는 함수 : Inf_CopyText()
 */
static void dm_describe( DRIVER_STATUS* status, const DM_CANDIDATE* c )
{
    Inf_CopyText( status->desc, c->match.desc, sizeof( status->desc ) );
    Inf_CopyText( status->provider, c->match.provider, sizeof( status->provider ) );
    Inf_CopyText( status->driverVer, c->match.driverVer, sizeof( status->driverVer ) );
    Inf_CopyText( status->infPath, c->infPath, sizeof( status->infPath ) );
    Inf_CopyText( status->service, c->match.service, sizeof( status->service ) );
    Inf_CopyText( status->matchedId, c->match.matchedId, sizeof( status->matchedId ) );
}

/**
 *  장치의 상태를 바꾸고, 달라졌으면 로그에 남기기
 *
 *  입력   : node (DM_NODE*) - 장치
 *           status (const DRIVER_STATUS*) - 드라이버의 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_bind_all() → dm_bind() → dm_set_status()
 *  호출하는 곳 : dm_bind()
 *  호출하는 함수 : memcmp(), DebugLog_Write(), Lock(), Unlock()
 */
static void dm_set_status( DM_NODE* node, const DRIVER_STATUS* status )
{
    static const char* const name[] = { "no driver", "kernel driver", "driver file", "user mode", "not needed", "error", "waiting" };
    if( memcmp( &node->status, status, sizeof( *status ) ) != 0 )
        DebugLog_Write( "DRIVER", "%s: %s %s %s%s", node->hwId, name[ status->state ],
                        status->state == DRIVER_STATE_FILE ? status->sysPath : status->service,
                        status->detail[ 0 ] ? "- " : "", status->detail );
    Lock( &gs_nodeLock );
    node->status = *status;
    Unlock( &gs_nodeLock );
}

/**
 *  커널에 들어 있는 드라이버로 시작하기 (한 번만 해 본다)
 *
 *  입력   : node (DM_NODE*) - 장치
 *           k (const DM_KERNEL_DRIVER*) - 커널 드라이버
 *  반환   : BOOL - 시작했으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_bind_all() → dm_bind() → dm_start_kernel()
 *  호출하는 곳 : dm_bind()
 */
static BOOL dm_start_kernel( DM_NODE* node, const DM_KERNEL_DRIVER* k )
{
    if( !k || node->kernelTried ) return FALSE;
    node->kernelTried = TRUE;
    if( k->start && !k->start( node->pci ) ) return FALSE;
    node->kernelName = k->name;
    return TRUE;
}

/**
 *  상태를 "커널 드라이버가 동작 중"으로 적기
 *
 *  입력   : node (DM_NODE*) - 장치
 *           status (DRIVER_STATUS*) - 상태
 *  출력   : status (DRIVER_STATUS*) - 상태
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_bind_all() → dm_bind() → dm_kernel_status()
 *  호출하는 곳 : dm_bind()
 *  호출하는 함수 : Inf_CopyText()
 */
static void dm_kernel_status( DM_NODE* node, DRIVER_STATUS* status )
{
    status->state = DRIVER_STATE_KERNEL;
    status->problem = DRIVER_PROBLEM_NONE;
    status->ntStatus = 0;
    status->sysPath[ 0 ] = '\0';
    Inf_CopyText( status->service, node->kernelName, sizeof( status->service ) );
}

/**
 *  장치 하나에 드라이버 붙이기 (이 파일의 중심)
 *
 *  기능   : 드라이버가 없는 장치에 드라이버를 붙인다
 *           순서
 *           1. 이미 커널 드라이버가 맡았으면 상태만 적는다 (디스크를 읽는 장치 등)
 *           2. 잘 맞는 INF부터 차례로 해 본다: 앱이 다루는 장치, 드라이버가 필요 없는 장치, 커널 드라이버를 가리키는 INF, 드라이버 파일
 *           3. 드라이버 폴더가 있는 디스크가 아직 안 나타났으면 기다린다
 *           4. 모두 안 되면 커널 드라이버를 쓰고, 그것도 없으면 "드라이버 없음"이다
 *  입력   : node (DM_NODE*) - 장치
 *           infs (const DM_INFS*) - 읽어 둔 INF 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_bind_all() → dm_bind()
 *  호출하는 곳 : dm_bind_all()
 *  호출하는 함수 : AllocateMemory(), dm_kernel_driver(), FreeMemory(), dm_candidates(), memset(), dm_start_kernel(), dm_describe(), Inf_CopyText(), sprintf(), dm_kernel_status() 외 3개
 */
static void dm_bind( DM_NODE* node, const DM_INFS* infs )
{
    DM_CANDIDATE* list = ( DM_CANDIDATE* )AllocateMemory( sizeof( DM_CANDIDATE ) * DM_MAX_CANDIDATES );
    DRIVER_STATUS failed, status;                       // failed: 가장 잘 맞는 INF가 실패한 이유
    BOOL hasFailed = FALSE;
    const DM_KERNEL_DRIVER* k = dm_kernel_driver( node );
    if( !list || node->image )
    {
        if( list ) FreeMemory( list );
        return;
    }
    int count = dm_candidates( node, infs, list );
    memset( &failed, 0, sizeof( failed ) );

    if( k && k->early ) dm_start_kernel( node, k );
    BOOL passive = ( k && !k->early && !k->start ) ? TRUE : FALSE;     // 펌웨어가 켜 둔 화면: 파일을 언제든 시도할 수 있다
    if( node->kernelName && !passive )
    {
        // 이미 커널 드라이버가 쓰고 있다: INF에서 이름만 얻는다. 전에 실패한 파일의 설명은 남긴다
        memset( &status, 0, sizeof( status ) );
        if( count ) dm_describe( &status, &list[ 0 ] );
        if( count && !list[ 0 ].match.inKernel && list[ 0 ].match.sysName[ 0 ] )
        {
            if( node->status.state == DRIVER_STATE_KERNEL && node->status.detail[ 0 ] )
                Inf_CopyText( status.detail, node->status.detail, sizeof( status.detail ) );
            else
                sprintf( status.detail, "%s is used after a restart", list[ 0 ].match.sysName );
            if( !k || k->early ) sprintf( status.detail, "%s is not used: the kernel already runs this device", list[ 0 ].match.sysName );
        }
        dm_kernel_status( node, &status );
        dm_set_status( node, &status );
        FreeMemory( list );
        return;
    }

    for( int i = 0 ; i < count ; i++ )
    {
        const INF_MATCH* m = &list[ i ].match;
        BOOL done = TRUE;
        memset( &status, 0, sizeof( status ) );
        dm_describe( &status, &list[ i ] );
        if( m->userModeApp[ 0 ] )
        {
            status.state = DRIVER_STATE_USERMODE;
            sprintf( status.detail, "This device is run by the program %s", m->userModeApp );
        }
        else if( m->nullDriver ) status.state = DRIVER_STATE_NOTNEEDED;
        else if( m->inKernel )
        {
            if( k && Inf_CompareText( k->name, m->service ) == 0 && ( node->kernelName || dm_start_kernel( node, k ) ) )
                dm_kernel_status( node, &status );
            else
            {
                done = FALSE;
                status.problem = DRIVER_PROBLEM_START;
                sprintf( status.detail, "The kernel driver %s could not start this device", m->service );
            }
        }
        else if( m->sysName[ 0 ] )
        {
            done = dm_start_file( node, &list[ i ], &status );
            if( done ) status.state = DRIVER_STATE_FILE;
        }
        else
        {
            done = FALSE;
            status.problem = DRIVER_PROBLEM_NOTINSTALLED;
            sprintf( status.detail, "The INF names no driver file" );
        }
        if( done )
        {
            if( hasFailed && !status.detail[ 0 ] ) Inf_CopyText( status.detail, failed.detail, sizeof( status.detail ) );
            dm_set_status( node, &status );
            FreeMemory( list );
            return;
        }
        if( !hasFailed ) { failed = status; hasFailed = TRUE; }
        if( node->image ) break;                        // 드라이버가 응답하지 않아 장치를 쥐고 있다
    }

    status = failed;
    if( gs_waiting && gs_folderCount == 0 && !hasFailed && ( !k || k->mayWait ) )
        status.state = DRIVER_STATE_WAITING;
    else if( !node->image && ( node->kernelName || dm_start_kernel( node, k ) ) )
        dm_kernel_status( node, &status );
    else if( hasFailed )
        status.state = DRIVER_STATE_ERROR;
    else
    {
        status.state = DRIVER_STATE_NONE;
        status.problem = DRIVER_PROBLEM_NOTINSTALLED;
        if( k ) sprintf( status.detail, "The kernel driver %s does not support this device", k->name );
    }
    dm_set_status( node, &status );
    FreeMemory( list );
}

/* ---------------------------------------------------------------------------
 * 장치 목록
 * ------------------------------------------------------------------------- */
/**
 *  장치 목록에 새 장치 넣기
 *
 *  입력   : bus (int) - DM_BUS_PCI 또는 DM_BUS_USB
 *  반환   : DM_NODE* - 장치, 자리가 없으면 NULL
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_add_node()
 *  호출하는 곳 : dm_poll_usb(), DriverManager_Boot()
 *  호출하는 함수 : AllocateMemory(), memset(), Lock(), Unlock()
 */
static DM_NODE* dm_add_node( int bus )
{
    for( int i = 0 ; i < DM_MAX_NODES ; i++ )
    {
        if( gs_nodes[ i ] ) continue;
        DM_NODE* node = ( DM_NODE* )AllocateMemory( sizeof( DM_NODE ) );
        if( !node ) return NULL;
        memset( node, 0, sizeof( DM_NODE ) );
        node->bus = bus;
        node->status.state = DRIVER_STATE_WAITING;
        Lock( &gs_nodeLock );
        gs_nodes[ i ] = node;
        Unlock( &gs_nodeLock );
        return node;
    }
    return NULL;
}

/**
 *  뽑힌 장치를 목록에서 빼기
 *
 *  입력   : index (int) - 목록의 번호
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_poll_usb() → dm_remove_node()
 *  호출하는 곳 : dm_poll_usb()
 *  호출하는 함수 : DebugLog_Write(), dm_stop_file(), Lock(), Unlock(), FreeMemory()
 */
static void dm_remove_node( int index )
{
    DM_NODE* node = gs_nodes[ index ];
    DebugLog_Write( "DRIVER", "REMOVED %s", node->hwId );
    BOOL released = dm_stop_file( node, TRUE );
    Lock( &gs_nodeLock );
    gs_nodes[ index ] = NULL;
    Unlock( &gs_nodeLock );
    if( released && node->params ) FreeMemory( node->params );
    if( released ) FreeMemory( node );                  // 아니면 드라이버가 아직 pdo를 쓸 수 있다
}

/**
 *  새로 꽂힌 USB 장치와 뽑힌 USB 장치 찾기
 *
 *  기능   : 새로 꽂힌 USB 장치와 뽑힌 USB 장치를 찾는다. 드라이버를 붙일 장치가 있으면 TRUE
 *  입력   : 없음
 *  반환   : BOOL - 드라이버를 붙일 장치가 새로 있으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_poll_usb()
 *  호출하는 곳 : dm_task()
 *  호출하는 함수 : usb_acquireDevice(), usb_releaseDevice(), dm_remove_node(), dm_add_node(), dm_usb_ids(), dm_usb_kernel_driver()
 */
static BOOL dm_poll_usb( void )
{
    BOOL added = FALSE;
    for( int i = 0 ; i < DM_MAX_NODES ; i++ )
    {
        DM_NODE* node = gs_nodes[ i ];
        if( !node || node->bus != DM_BUS_USB ) continue;
        usb_device_t* u = usb_acquireDevice( node->usbSlot );
        BOOL present = ( u == node->usb ) ? TRUE : FALSE;
        if( u ) usb_releaseDevice( u );
        if( !present ) dm_remove_node( i );
    }
    for( int slot = 0 ; slot < USB_MAX_REGISTERED_DEVICES ; slot++ )
    {
        BOOL known = FALSE;
        usb_device_t* u = usb_acquireDevice( slot );
        if( !u ) continue;
        for( int i = 0 ; i < DM_MAX_NODES && !known ; i++ )
            known = ( gs_nodes[ i ] && gs_nodes[ i ]->bus == DM_BUS_USB && gs_nodes[ i ]->usbSlot == slot ) ? TRUE : FALSE;
        DM_NODE* node = ( known || ( !u->vendor && !u->product ) ) ? NULL : dm_add_node( DM_BUS_USB );
        if( node )
        {
            node->usbSlot = slot;
            dm_usb_ids( node, u );
            node->kernelName = dm_usb_kernel_driver( u );
            __atomic_store_n( &node->usb, u, __ATOMIC_RELEASE );
            added = TRUE;
        }
        usb_releaseDevice( u );
    }
    return added;
}

/**
 *  드라이버가 없는 모든 장치에 드라이버 찾아 주기
 *
 *  기능   : 드라이버가 필요한 모든 장치에 드라이버를 찾아 준다
 *  입력   : infs (const DM_INFS*) - 읽어 둔 INF 목록
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan() → dm_bind_all()
 *  호출하는 곳 : dm_scan(), dm_update()
 *  호출하는 함수 : dm_bind()
 */
static void dm_bind_all( const DM_INFS* infs )
{
    for( int i = 0 ; i < DM_MAX_NODES ; i++ )
        if( gs_nodes[ i ] && !gs_nodes[ i ]->image && gs_nodes[ i ]->status.state != DRIVER_STATE_USERMODE )
            dm_bind( gs_nodes[ i ], infs );
}

/**
 *  INF를 읽고 모든 장치에 드라이버 붙이기
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → dm_scan()
 *  호출하는 곳 : dm_task(), DriverManager_Boot()
 *  호출하는 함수 : VFS_GetGeneration(), dm_load_infs(), dm_bind_all(), dm_free_infs()
 */
static void dm_scan( void )
{
    DM_INFS infs;
    gs_generation = VFS_GetGeneration();
    dm_load_infs( &infs );
    if( gs_folderCount > 0 ) gs_waiting = FALSE;
    dm_bind_all( &infs );
    dm_free_infs( &infs );
    if( !gs_waiting ) gs_bootBound = TRUE;
}

/**
 *  더 알맞은 드라이버 파일이 생긴 장치의 드라이버 바꾸기
 *
 *  기능   : 사용자가 요청한 검색: 더 알맞은 드라이버 파일이 생긴 장치는 드라이버를 바꾼다
 *  입력   : installedInf (const char*) - 방금 설치한 INF의 경로, 없으면 NULL. 이 INF를 쓰는 장치는 다시 시작한다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_update()
 *  호출하는 곳 : dm_install(), dm_run_request(), dm_task()
 *  호출하는 함수 : AllocateMemory(), dm_load_infs(), dm_candidates(), dm_sys_path(), Inf_CompareText(), dm_stop_file(), FreeMemory(), dm_bind_all(), dm_free_infs()
 */
static void dm_update( const char* installedInf )
{
    DM_INFS infs;
    DM_CANDIDATE* list = ( DM_CANDIDATE* )AllocateMemory( sizeof( DM_CANDIDATE ) * DM_MAX_CANDIDATES );
    char path[ 128 ];
    dm_load_infs( &infs );
    for( int i = 0 ; list && i < DM_MAX_NODES ; i++ )
    {
        DM_NODE* node = gs_nodes[ i ];
        if( !node || !node->image || !dm_candidates( node, &infs, list ) || !list[ 0 ].match.sysName[ 0 ] || list[ 0 ].match.inKernel )
            continue;
        dm_sys_path( &list[ 0 ], path, sizeof( path ) );
        if( Inf_CompareText( path, node->status.sysPath ) != 0 || Inf_CompareText( list[ 0 ].match.driverVer, node->status.driverVer ) != 0 ||
            ( installedInf && Inf_CompareText( installedInf, list[ 0 ].infPath ) == 0 ) )
            dm_stop_file( node, FALSE );                // 아래에서 새 드라이버로 다시 시작한다
    }
    if( list ) FreeMemory( list );
    dm_bind_all( &infs );
    dm_free_infs( &infs );
}

/* ---------------------------------------------------------------------------
 * 앱의 요청 (장치 관리자)
 * ------------------------------------------------------------------------- */
/**
 *  파일 복사
 *
 *  입력   : from (const char*) - 원본
 *           to (const char*) - 받을 곳
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_run_request() → dm_install() → dm_copy_file()
 *  호출하는 곳 : dm_install()
 *  호출하는 함수 : dm_read_file(), VFS_WriteFile(), FreeMemory()
 */
static BOOL dm_copy_file( const char* from, const char* to )
{
    QWORD size;
    BYTE* data = dm_read_file( from, 16 * 1024 * 1024, &size );
    if( !data ) return FALSE;
    BOOL ok = VFS_WriteFile( to, data, size );
    FreeMemory( data );
    return ok;
}

/**
 *  드라이버 설치: INF와 함께 쓰는 파일을 WinApps/Drivers로 복사하고 장치에 붙이기
 *
 *  기능   : INF와 드라이버 파일을 WinApps/Drivers/로 복사하고 장치에 붙인다
 *           .dll, .exe, .cat, .pdb는 필요 없으므로 복사하지 않는다
 *  입력   : r (DM_REQUEST*) - 요청. message에 결과를 적는다
 *  출력   : r (DM_REQUEST*) - 요청. message에 결과를 적는다
 *  반환   : BOOL - 설치했으면 TRUE (맞는 장치가 없어도 TRUE)
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_run_request() → dm_install()
 *  호출하는 곳 : dm_run_request()
 *  호출하는 함수 : dm_has_extension(), strlen(), sprintf(), dm_read_file(), Inf_LoadText(), FreeMemory(), Inf_ListFiles(), memcpy(), dm_load_infs(), dm_free_infs() 외 6개
 */
static BOOL dm_install( DM_REQUEST* r )
{
    char files[ DM_MAX_FILES ][ 64 ], from[ 200 ], to[ 128 ], folder[ 128 ];
    QWORD size;
    DM_INFS infs;
    int slash = 0, used = 0, n;
    for( char* p = r->path ; *p ; p++ )
    {
        if( *p == '\\' ) *p = '/';
        if( *p == '/' ) slash = ( int )( p - r->path ) + 1;
    }
    if( !dm_has_extension( r->path, ".inf" ) || slash == 0 || strlen( r->path + slash ) > 90 )
    {
        sprintf( r->message, "Choose the .inf file of the driver." );
        return FALSE;
    }
    BYTE* raw = dm_read_file( r->path, INF_MAX_FILESIZE, &size );
    char* text = raw ? Inf_LoadText( raw, ( DWORD )size ) : NULL;
    if( raw ) FreeMemory( raw );
    int count = text ? Inf_ListFiles( text, files, DM_MAX_FILES ) : 0;
    if( text ) FreeMemory( text );
    // Windows의 설정 화면과 도구는 여기서 쓰지 않으므로 없어도 된다
    int needed = 0;
    for( int i = 0 ; i < count ; i++ )
        if( !dm_has_extension( files[ i ], ".dll" ) && !dm_has_extension( files[ i ], ".exe" ) && !dm_has_extension( files[ i ], ".cat" ) &&
            !dm_has_extension( files[ i ], ".pdb" ) )
        {
            if( needed != i ) memcpy( files[ needed ], files[ i ], sizeof( files[ 0 ] ) );
            needed++;
        }
    count = needed;
    if( !text )
    {
        sprintf( r->message, "Cannot read %s", r->path );
        return FALSE;
    }

    dm_load_infs( &infs );                              // 드라이버 폴더 목록을 새로 만든다
    dm_free_infs( &infs );
    if( gs_folderCount == 0 )
    {
        sprintf( r->message, "No disk with a %s folder was found.", DM_FOLDER );
        return FALSE;
    }
    Inf_CopyText( folder, r->path, slash );
    BOOL inside = FALSE;
    for( int i = 0 ; i < gs_folderCount ; i++ )
        if( Inf_CompareText( folder, gs_folders[ i ] ) == 0 ) inside = TRUE;
    Inf_CopyText( to, r->path, sizeof( to ) );
    for( int i = 0 ; i < count ; i++ )
    {
        sprintf( from, "%s/%s", folder, files[ i ] );
        if( VFS_GetFileSize( from ) > 0 ) continue;
        sprintf( r->message, "%s is missing next to the .inf file.", files[ i ] );
        return FALSE;
    }
    for( int i = 0 ; !inside && i <= count ; i++ )      // INF는 마지막에 복사한다
    {
        const char* name = ( i < count ) ? files[ i ] : r->path + slash;
        sprintf( from, "%s/%s", folder, name );
        sprintf( to, "%s/%s", gs_folders[ 0 ], name );
        if( dm_copy_file( from, to ) ) continue;
        sprintf( r->message, "Cannot write %s", to );
        return FALSE;
    }

    // 새로 설치하면 전에 막았거나 끈 기록을 지우고 다시 시험한다
    for( int i = 0 ; i < count ; i++ )
        if( dm_has_extension( files[ i ], ".sys" ) )
        {
            sprintf( from, "%s/%s", inside ? folder : gs_folders[ 0 ], files[ i ] );
            DriverGuard_Set( from, TRUE );
        }
    DebugLog_Write( "DRIVER", "INSTALL %s", to );
    dm_update( to );
    n = sprintf( r->message, "Installed %s", to );
    for( int i = 0 ; i < DM_MAX_NODES ; i++ )
    {
        DM_NODE* node = gs_nodes[ i ];
        if( !node || Inf_CompareText( node->status.infPath, to ) != 0 || used++ ) continue;
        char part[ 100 ];
        Inf_CopyText( part, node->status.detail[ 0 ] ? node->status.detail : "The device is working.", sizeof( part ) );
        n += sprintf( r->message + n, "\n%s", node->status.state == DRIVER_STATE_FILE ? "The device is working." : part );
    }
    if( !used ) sprintf( r->message + n, "\nNo connected device uses it." );
    return TRUE;
}

/**
 *  드라이버 켜기, 끄기, 지우기 (dm_task에서)
 *
 *  기능   : .inf가 말하는 .sys를 쓰는 장치를 모두 멈춘다. 그 장치는 다른 드라이버(커널의 드라이버도)가 맡을 수 있다
 *             - 지울 때 다른 .inf도 쓰는 파일은 남긴다
 *  입력   : r (DM_REQUEST*) - op와 .inf의 경로
 *  출력   : r->message - 결과를 설명하는 글
 *  반환   : BOOL - 성공 여부
 *  콜스택 : (태스크) dm_task() → dm_run_request() → dm_control()
 *  호출하는 함수 : dm_load_infs(), Inf_ListFiles(), dm_stop_file(), DriverGuard_Set(), VFS_DeleteFile(), dm_update()
 */
static BOOL dm_control( DM_REQUEST* r )
{
    char ( *files )[ 64 ] = ( char ( * )[ 64 ] )AllocateMemory( DM_MAX_FILES * 64 * 2 );
    char path[ 200 ];
    int slash = 0, count = 0, drivers = 0, n = 0;
    BOOL stuck = FALSE;
    DM_INFS infs;
    if( !files ) return FALSE;
    for( char* p = r->path ; *p ; p++ )
    {
        if( *p == '\\' ) *p = '/';
        if( *p == '/' ) slash = ( int )( p - r->path ) + 1;
    }
    dm_load_infs( &infs );
    const DM_INF* inf = NULL;
    for( int i = 0 ; i < infs.count && !inf ; i++ )
        if( Inf_CompareText( infs.inf[ i ].path, r->path ) == 0 ) inf = &infs.inf[ i ];
    if( !inf )
    {
        sprintf( r->message, "%s is not an installed driver (.inf).", r->path );
        dm_free_infs( &infs );
        FreeMemory( files );
        return FALSE;
    }
    count = Inf_ListFiles( inf->text, files, DM_MAX_FILES );
    r->path[ slash ? slash - 1 : 0 ] = '\0';           // 이제 폴더다
    for( int i = 0 ; i < count ; i++ )
    {
        if( !dm_has_extension( files[ i ], ".sys" ) ) continue;
        drivers++;
        sprintf( path, "%s/%s", r->path, files[ i ] );
        for( int k = 0 ; r->op != DRIVER_CONTROL_ENABLE && k < DM_MAX_NODES ; k++ )
            if( gs_nodes[ k ] && gs_nodes[ k ]->image && Inf_CompareText( gs_nodes[ k ]->image->path, path ) == 0 &&
                !dm_stop_file( gs_nodes[ k ], FALSE ) ) stuck = TRUE;
        DriverGuard_Set( path, r->op != DRIVER_CONTROL_DISABLE );
    }
    BOOL ok = drivers > 0;
    if( !ok ) sprintf( r->message, "%s names no driver file.", inf->path );
    else if( r->op == DRIVER_CONTROL_REMOVE )
    {
        for( int i = 0 ; i < count ; i++ )
        {
            BOOL shared = FALSE;
            for( int k = 0 ; k < infs.count && !shared ; k++ )
            {
                // 같은 폴더의 다른 .inf
                if( &infs.inf[ k ] == inf || memcmp( infs.inf[ k ].path, inf->path, slash ) != 0 ) continue;
                int others = Inf_ListFiles( infs.inf[ k ].text, files + DM_MAX_FILES, DM_MAX_FILES );
                for( int m = 0 ; m < others ; m++ )
                    if( Inf_CompareText( files[ DM_MAX_FILES + m ], files[ i ] ) == 0 ) shared = TRUE;
            }
            sprintf( path, "%s/%s", r->path, files[ i ] );
            if( !shared && VFS_GetFileSize( path ) > 0 ) VFS_DeleteFile( path );
        }
        ok = VFS_DeleteFile( inf->path );
        n = sprintf( r->message, ok ? "Removed %s." : "Cannot delete %s.", inf->path );
    }
    else n = sprintf( r->message, r->op == DRIVER_CONTROL_DISABLE ? "Turned off %s." : "Turned on %s.", inf->path );
    if( stuck ) sprintf( r->message + n, " The driver did not stop: restart the computer." );
    DebugLog_Write( "DRIVER", "CONTROL %s", r->message );
    dm_free_infs( &infs );
    FreeMemory( files );
    dm_update( NULL );
    return ok;
}

/**
 *  앱의 요청 하나 처리하기 (경로가 비었으면 다시 찾기)
 *
 *  입력   : r (DM_REQUEST*) - 요청. 끝나면 state가 3이 된다
 *  출력   : r (DM_REQUEST*) - 요청. 끝나면 state가 3이 된다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task() → dm_run_request()
 *  호출하는 곳 : dm_task()
 *  호출하는 함수 : dm_install(), dm_update(), sprintf(), GetTickCount()
 */
static void dm_run_request( DM_REQUEST* r )
{
    if( r->op ) r->ok = dm_control( r );
    else if( r->path[ 0 ] ) r->ok = dm_install( r );
    else
    {
        dm_update( NULL );
        r->ok = TRUE;
        sprintf( r->message, "The driver folders were searched again." );
    }
    r->doneAt = GetTickCount();
    __atomic_store_n( &r->state, 3, __ATOMIC_RELEASE );
}

/**
 *  관리자 태스크에 일을 맡기고 끝나기를 기다리기
 *
 *  기능   : 드라이버의 스레드가 앱에 딸리지 않도록 모든 일은 관리자 태스크가 한다
 *  입력   : path (const char*) - INF의 경로, 빈 문자열이면 다시 찾기
 *           capacity (int) - 받을 곳의 크기
 *  출력   : message (char*) - 결과 설명
 *  반환   : BOOL - 성공이면 TRUE, 60초 안에 끝나지 않으면 FALSE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_InstallDriver() → DriverManager_InstallInf() → dm_request()
 *           또는 부트로더 → START → Main() → … → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → DriverManager_Rescan() → dm_request()
 *  호출하는 곳 : DriverManager_InstallInf(), DriverManager_Rescan()
 *  호출하는 함수 : Inf_CopyText(), GetTickCount(), Sleep()
 */
static BOOL dm_request( int op, const char* path, char* message, int capacity )
{
    for( int i = 0 ; i < 4 ; i++ )
    {
        DM_REQUEST* r = &gs_requests[ i ];
        if( !__sync_bool_compare_and_swap( &r->state, 0, 1 ) ) continue;
        r->op = op;
        Inf_CopyText( r->path, path, sizeof( r->path ) );
        r->message[ 0 ] = '\0';
        __atomic_store_n( &r->state, 2, __ATOMIC_RELEASE );
        QWORD start = GetTickCount();
        while( __atomic_load_n( &r->state, __ATOMIC_ACQUIRE ) != 3 )
        {
            if( GetTickCount() - start > DM_REQUEST_MS )
            {
                Inf_CopyText( message, "The driver manager does not answer.", capacity );
                return FALSE;
            }
            Sleep( 10 );
        }
        BOOL ok = r->ok;
        Inf_CopyText( message, r->message, capacity );
        __atomic_store_n( &r->state, 0, __ATOMIC_RELEASE );
        return ok;
    }
    Inf_CopyText( message, "The driver manager is busy.", capacity );
    return FALSE;
}

/**
 *  INF 파일로 드라이버 설치 (장치 관리자 앱)
 *
 *  입력   : path (const char*) - INF의 경로
 *           capacity (int) - 받을 곳의 크기
 *  출력   : message (char*) - 결과 설명
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_InstallDriver() → DriverManager_InstallInf()
 *  호출하는 곳 : w32_JG_InstallDriver()
 *  호출하는 함수 : strlen(), Inf_CopyText(), dm_request()
 */
BOOL DriverManager_InstallInf( const char* path, char* message, int capacity )
{
    if( !path || !path[ 0 ] || strlen( path ) >= sizeof( gs_requests[ 0 ].path ) )
    {
        Inf_CopyText( message, "The path is empty or too long.", capacity );
        return FALSE;
    }
    return dm_request( 0, path, message, capacity );
}

/**
 *  설치한 드라이버를 켜거나, 끄거나, 지우기
 *
 *  입력   : op (int) - DRIVER_CONTROL_...
 *           infPath (const char*) - 드라이버 폴더 안의 .inf
 *           capacity (int) - message의 크기
 *  출력   : message (char*) - 결과를 설명하는 글
 *  반환   : BOOL - 성공 여부
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_DriverControl() → DriverManager_Control() → dm_request() → (dm_task) dm_control()
 */
BOOL DriverManager_Control( int op, const char* infPath, char* message, int capacity )
{
    if( op < DRIVER_CONTROL_ENABLE || op > DRIVER_CONTROL_REMOVE || !infPath || !infPath[ 0 ] || strlen( infPath ) >= sizeof( gs_requests[ 0 ].path ) )
    {
        Inf_CopyText( message, "The request is not valid.", capacity );
        return FALSE;
    }
    return dm_request( op, infPath, message, capacity );
}

/**
 *  드라이버 폴더를 다시 찾기 (장치 관리자 앱)
 *
 *  입력   : capacity (int) - 받을 곳의 크기
 *  출력   : message (char*) - 결과 설명
 *  반환   : BOOL - 성공이면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_RescanDrivers() → DriverManager_Rescan()
 *           또는 부트로더 → START → Main() → StartWindowManager() → (태스크) ApplicationPanelGUITask() → ProcessApplicationPanelWindowEvent() → (태스크) SettingsAppTask() → Click() → DriverManager_Rescan()
 *  호출하는 곳 : Click(), w32_JG_RescanDrivers()
 *  호출하는 함수 : dm_request()
 */
BOOL DriverManager_Rescan( char* message, int capacity ) { return dm_request( 0, "", message, capacity ); }

/**
 *  장치의 드라이버 상태 얻기
 *
 *  입력   : pci (const pciDev_t*) - PCI 장치 또는 NULL
 *           usb (const usb_device_t*) - USB 장치 또는 NULL
 *  출력   : out (DRIVER_STATUS*) - 상태
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices() → DriverManager_GetPciStatus() → dm_get_status()
 *  호출하는 곳 : DriverManager_GetPciStatus(), DriverManager_GetUsbStatus()
 *  호출하는 함수 : Lock(), Unlock()
 */
static BOOL dm_get_status( const pciDev_t* pci, const usb_device_t* usb, DRIVER_STATUS* out )
{
    BOOL found = FALSE;
    Lock( &gs_nodeLock );
    for( int i = 0 ; i < DM_MAX_NODES && !found ; i++ )
        if( gs_nodes[ i ] && ( ( pci && gs_nodes[ i ]->pci == pci ) || ( usb && gs_nodes[ i ]->usb == usb ) ) )
        {
            *out = gs_nodes[ i ]->status;
            found = TRUE;
        }
    Unlock( &gs_nodeLock );
    return found;
}

/**
 *  PCI 장치의 드라이버 상태
 *
 *  입력   : dev (const pciDev_t*) - PCI 장치
 *  출력   : out (DRIVER_STATUS*) - 상태
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices() → DriverManager_GetPciStatus()
 *  호출하는 곳 : jg_enum_devices()
 *  호출하는 함수 : dm_get_status()
 */
BOOL DriverManager_GetPciStatus( const pciDev_t* dev, DRIVER_STATUS* out ) { return dm_get_status( dev, NULL, out ); }
/**
 *  USB 장치의 드라이버 상태
 *
 *  입력   : dev (const usb_device_t*) - USB 장치
 *  출력   : out (DRIVER_STATUS*) - 상태
 *  반환   : BOOL - 찾았으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_EnumHardwareDevices() → jg_enum_devices() → DriverManager_GetUsbStatus()
 *  호출하는 곳 : jg_enum_devices()
 *  호출하는 함수 : dm_get_status()
 */
BOOL DriverManager_GetUsbStatus( const usb_device_t* dev, DRIVER_STATUS* out ) { return dm_get_status( NULL, dev, out ); }

/**
 *  "이 장치는 앱이 직접 다룬다"고 적기
 *
 *  기능   : 앱(wifimgr.exe 등)이 장치를 직접 다루기 시작했다. 드라이버가 동작 중인 장치는 바꾸지 않는다
 *  입력   : hwId (const char*) - 하드웨어 ID
 *           app (const char*) - 앱의 이름
 *           desc (const char*) - 장치의 이름, 없으면 NULL
 *  반환   : BOOL - 장치를 찾았으면 TRUE
 *  콜스택 : Win32 앱 → [gs_vWin32Exports] w32_JG_BindWinDriver() → DriverManager_SetUserMode()
 *  호출하는 곳 : w32_JG_BindWinDriver()
 *  호출하는 함수 : Lock(), Inf_CompareText(), Inf_CopyText(), sprintf(), Unlock()
 */
BOOL DriverManager_SetUserMode( const char* hwId, const char* app, const char* desc )
{
    BOOL found = FALSE;
    Lock( &gs_nodeLock );
    for( int i = 0 ; i < DM_MAX_NODES ; i++ )
    {
        DM_NODE* node = gs_nodes[ i ];
        if( !node || node->image || node->kernelName || Inf_CompareText( node->hwId, hwId ) != 0 ) continue;
        node->status.state = DRIVER_STATE_USERMODE;
        node->status.problem = DRIVER_PROBLEM_NONE;
        if( desc && desc[ 0 ] && !node->status.desc[ 0 ] ) Inf_CopyText( node->status.desc, desc, sizeof( node->status.desc ) );
        char name[ 64 ];
        Inf_CopyText( name, app, sizeof( name ) );
        sprintf( node->status.detail, "In use by the program %s", name );
        found = TRUE;
    }
    Unlock( &gs_nodeLock );
    return found;
}

/* ---------------------------------------------------------------------------
 * 부팅과 관리자 태스크
 * ------------------------------------------------------------------------- */
/**
 *  드라이버 관리자 태스크 (끝나지 않는다)
 *
 *  기능   : 0.2초마다 USB의 변화, 새 디스크, 드라이버 폴더의 새 파일(마지막 변화에서 1초 뒤), 앱의 요청을 확인한다
 *           부팅하고 10초가 지나면 드라이버 폴더가 있는 디스크를 더 기다리지 않는다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot() → (태스크) dm_task()
 *  호출하는 곳 : DriverManager_Boot()(주소를 넘김)
 *  호출하는 함수 : GetTickCount(), VFS_GetDriverFolderChanges(), dm_poll_usb(), DebugLog_Write(), dm_update(), VFS_GetGeneration(), dm_scan(), dm_run_request(), Sleep()
 */
static void dm_task( void )
{
    QWORD start = GetTickCount();
    DWORD changes = VFS_GetDriverFolderChanges(), handled = changes;
    QWORD changedAt = 0;
    while( TRUE )
    {
        BOOL scan = dm_poll_usb();
        // WinApps/Drivers에 파일이 들어왔다: 복사가 끝나고 1초 동안 조용하면 바로 드라이버를 찾는다
        DWORD now = VFS_GetDriverFolderChanges();
        if( now != changes )
        {
            changes = now;
            changedAt = GetTickCount();
        }
        else if( changes != handled && GetTickCount() - changedAt >= 1000 )
        {
            handled = changes;
            DebugLog_Write( "DRIVER", "New files in %s", DM_FOLDER );
            dm_update( NULL );
        }
        if( VFS_GetGeneration() != gs_generation ) scan = TRUE;         // 디스크가 추가되거나 빠졌다
        if( gs_waiting && GetTickCount() - start >= DM_WAIT_MS )
        {
            gs_waiting = FALSE;                         // 드라이버 폴더 없이 커널 드라이버로 시작한다
            scan = TRUE;
        }
        if( scan ) dm_scan();
        for( int i = 0 ; i < 4 ; i++ )
        {
            int state = __atomic_load_n( &gs_requests[ i ].state, __ATOMIC_ACQUIRE );
            if( state == 2 ) dm_run_request( &gs_requests[ i ] );
            else if( state == 3 && GetTickCount() - gs_requests[ i ].doneAt > 5000 ) gs_requests[ i ].state = 0;    // 요청한 앱이 끝났다
        }
        Sleep( 200 );
    }
}

/**
 *  부팅 때 있던 장치에 드라이버를 다 붙였는가
 *
 *  입력   : 없음
 *  반환   : BOOL - 다 붙였으면 TRUE
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → (태스크) BootNetworkDhcpTask() → DriverManager_IsBootBindingDone()
 *  호출하는 곳 : BootNetworkDhcpTask()
 */
BOOL DriverManager_IsBootBindingDone( void ) { return gs_bootBound; }

/**
 *  드라이버 관리자 시작 (부팅할 때 한 번)
 *
 *  기능   : PCI 장치를 목록에 넣고, 읽을 수 있는 디스크에서 드라이버를 찾아 붙인 뒤, 관리자 태스크를 만든다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → BootDevices() → DriverManager_Boot()
 *  호출하는 곳 : BootDevices()
 *  호출하는 함수 : DriverKernel_Initialize(), dm_bus_dispatch()(주소를 넘김), dm_add_node(), dm_pci_ids(), DebugLog_Write(), dm_scan(), CreateTask(), dm_task()(주소를 넘김)
 */
void DriverManager_Boot( void )
{
    DriverKernel_Initialize();
    DriverGuard_Start();
    gs_busDriver.Type = 4;
    gs_busDriver.Size = sizeof( gs_busDriver );
    for( int i = 0 ; i <= IRP_MJ_MAXIMUM_FUNCTION ; i++ ) gs_busDriver.MajorFunction[ i ] = dm_bus_dispatch;
    for( element* e = pci_devices.head ; e ; e = e->next )
    {
        DM_NODE* node = e->data ? dm_add_node( DM_BUS_PCI ) : NULL;
        if( !node ) continue;
        node->pci = ( pciDev_t* )e->data;
        dm_pci_ids( node );
        if( node->pci->classID == 0x02 )
            DebugLog_Write( "DRIVER", "NIC %u:%u.%u %s irq=%u", ( DWORD )node->pci->bus, ( DWORD )node->pci->device,
                            ( DWORD )node->pci->func, node->hwId, ( DWORD )node->pci->irq );
    }
    dm_scan();
    // [비트] TASK_FLAGS_LOW, TASK_FLAGS_THREAD, TASK_FLAGS_SYSTEM 표시를 함께 쓴다
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0, ( QWORD )dm_task, TASK_LOADBALANCINGID );
}

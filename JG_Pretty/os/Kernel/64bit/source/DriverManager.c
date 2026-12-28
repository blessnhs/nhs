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

#include "DriverKernel.h"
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
static BOOL dm_start_pcnet32( pciDev_t* dev )
{
    static BOOL started;                // 이 드라이버는 첫 번째 카드 하나만 다룬다
    if( started || dev->deviceID != 0x2000 ) return FALSE;
    started = TRUE;
    return pcnet32_acthandler( DEV_ACT_INIT, 0, 0 ) ? TRUE : FALSE;
}

static BOOL dm_start_rtl8169( pciDev_t* dev )
{
    // RTL8139 계열은 레지스터가 전혀 다르다
    if( dev->deviceID == 0x8139 || dev->deviceID == 0x8138 || dev->deviceID == 0x8129 ) return FALSE;
    return rtl8169_installDevice( dev );
}

static BOOL dm_start_audio( pciDev_t* dev, void ( *install )( pciDev_t* ), BOOL ( *ready )( void ) )
{
    if( ready() ) return FALSE;
    install( dev );
    return ready();
}
static BOOL dm_start_hda( pciDev_t* dev )  { return HDA_InstallDevice( dev ); }     // the graphics card has one too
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

/* usb_setupDevice()가 장치를 연결할 때 이미 시작한 클래스 드라이버 */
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
static char* dm_add_hw( INF_IDS* ids )     { return ids->hwCount < 8 ? ids->hw[ ids->hwCount++ ] : ids->hw[ 7 ]; }
static char* dm_add_compat( INF_IDS* ids ) { return ids->compatCount < 16 ? ids->compat[ ids->compatCount++ ] : ids->compat[ 15 ]; }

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

static void dm_usb_class_ids( INF_IDS* ids, BYTE cls, BYTE sub, BYTE protocol )
{
    if( ids->compatCount > 13 ) return;
    sprintf( dm_add_compat( ids ), "USB\\Class_%02X&SubClass_%02X&Prot_%02X", ( DWORD )cls, ( DWORD )sub, ( DWORD )protocol );
    sprintf( dm_add_compat( ids ), "USB\\Class_%02X&SubClass_%02X", ( DWORD )cls, ( DWORD )sub );
    sprintf( dm_add_compat( ids ), "USB\\Class_%02X", ( DWORD )cls );
}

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
static BOOL dm_has_extension( const char* name, const char* extension )
{
    int n = ( int )strlen( name ), e = ( int )strlen( extension );
    return ( n > e && Inf_CompareText( name + n - e, extension ) == 0 ) ? TRUE : FALSE;
}

/* 파일 전체를 읽는다. FreeMemory()로 해제한다 */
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

/* 폴더의 INF를 읽는다. 드라이버를 폴더째 넣을 수 있게 하위 폴더도 두 단계까지 본다 */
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

static void dm_free_infs( DM_INFS* infs )
{
    for( int i = 0 ; i < infs->count ; i++ ) FreeMemory( infs->inf[ i ].text );
    if( infs->inf ) FreeMemory( infs->inf );
    infs->inf = NULL;
    infs->count = 0;
}

/* 장치에 맞는 INF를 잘 맞는 순서로 늘어놓는다 */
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

static void NTAPI dm_interface_reference( PVOID context ) { ( void )context; }
static BOOLEAN NTAPI dm_interface_translate( PVOID context, PHYSICAL_ADDRESS address, ULONG length, ULONG* space, PHYSICAL_ADDRESS* out )
{
    ( void )context; ( void )length; ( void )space;
    *out = address;
    return TRUE;
}
static PVOID NTAPI dm_interface_dma( PVOID context, PVOID description, ULONG* registers )
{
    return DriverNtos_GetDmaAdapter( ( DEVICE_OBJECT* )context, description, registers );
}
static ULONG NTAPI dm_interface_set( PVOID context, ULONG type, PVOID buffer, ULONG offset, ULONG length )
{
    return type ? 0 : DriverManager_ConfigSpace( ( DEVICE_OBJECT* )context, offset, buffer, length, TRUE );
}
static ULONG NTAPI dm_interface_get( PVOID context, ULONG type, PVOID buffer, ULONG offset, ULONG length )
{
    return type ? 0 : DriverManager_ConfigSpace( ( DEVICE_OBJECT* )context, offset, buffer, length, FALSE );
}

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

const pciDev_t* DriverManager_GetPci( const DEVICE_OBJECT* pdo )
{
    DM_NODE* node = dm_node_from_pdo( pdo );
    return node ? node->pci : NULL;
}

const char* DriverManager_GetParams( const DEVICE_OBJECT* pdo )
{
    DM_NODE* node = dm_node_from_pdo( pdo );
    return node ? node->params : NULL;
}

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
static void dm_pci_enable( pciDev_t* d, BOOL enable )
{
    uint8_t power = 0;
    if( enable && pci_getExtendedCapability( d, 0x01, &power ) )
    {
        WORD state = ( WORD )pci_configRead( d, ( uint8_t )( power + 4 ), 2 );
        if( state & 3 )                                 // 절전 상태(D3)에서 깨운다
        {
            pci_configWrite_word( d, ( uint8_t )( power + 4 ), ( uint16_t )( state & ~3 ) );
            Sleep( 10 );
        }
    }
    WORD command = ( WORD )pci_configRead( d, PCI_COMMAND, 2 );
    if( enable ) command = ( WORD )( ( command | PCI_CMD_IO | PCI_CMD_MMIO | PCI_CMD_BUSMASTER ) & ~PCI_CMD_INTERRUPTDISABLE );
    else         command = ( WORD )( command & ~PCI_CMD_BUSMASTER );    // 해제한 메모리에 쓰지 못하게 한다
    pci_configWrite_word( d, PCI_COMMAND, command );
}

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

/* 장치를 드라이버에서 떼어 낸다. 드라이버가 장치 객체를 놓지 않으면 FALSE */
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
    DriverKernel_Release( image );
    return TRUE;
}

static BOOL dm_start_file( DM_NODE* node, const DM_CANDIDATE* c, DRIVER_STATUS* status )
{
    CM_RESOURCE_LIST resources;
    dm_sys_path( c, status->sysPath, sizeof( status->sysPath ) );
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
static void dm_describe( DRIVER_STATUS* status, const DM_CANDIDATE* c )
{
    Inf_CopyText( status->desc, c->match.desc, sizeof( status->desc ) );
    Inf_CopyText( status->provider, c->match.provider, sizeof( status->provider ) );
    Inf_CopyText( status->driverVer, c->match.driverVer, sizeof( status->driverVer ) );
    Inf_CopyText( status->infPath, c->infPath, sizeof( status->infPath ) );
    Inf_CopyText( status->service, c->match.service, sizeof( status->service ) );
    Inf_CopyText( status->matchedId, c->match.matchedId, sizeof( status->matchedId ) );
}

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

static BOOL dm_start_kernel( DM_NODE* node, const DM_KERNEL_DRIVER* k )
{
    if( !k || node->kernelTried ) return FALSE;
    node->kernelTried = TRUE;
    if( k->start && !k->start( node->pci ) ) return FALSE;
    node->kernelName = k->name;
    return TRUE;
}

static void dm_kernel_status( DM_NODE* node, DRIVER_STATUS* status )
{
    status->state = DRIVER_STATE_KERNEL;
    status->problem = DRIVER_PROBLEM_NONE;
    status->ntStatus = 0;
    status->sysPath[ 0 ] = '\0';
    Inf_CopyText( status->service, node->kernelName, sizeof( status->service ) );
}

/* 드라이버가 없는 장치에 드라이버를 붙인다 */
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

/* 새로 꽂힌 USB 장치와 뽑힌 USB 장치를 찾는다. 드라이버를 붙일 장치가 있으면 TRUE */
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

/* 드라이버가 필요한 모든 장치에 드라이버를 찾아 준다 */
static void dm_bind_all( const DM_INFS* infs )
{
    for( int i = 0 ; i < DM_MAX_NODES ; i++ )
        if( gs_nodes[ i ] && !gs_nodes[ i ]->image && gs_nodes[ i ]->status.state != DRIVER_STATE_USERMODE )
            dm_bind( gs_nodes[ i ], infs );
}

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

/* 사용자가 요청한 검색: 더 알맞은 드라이버 파일이 생긴 장치는 드라이버를 바꾼다 */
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
static BOOL dm_copy_file( const char* from, const char* to )
{
    QWORD size;
    BYTE* data = dm_read_file( from, 16 * 1024 * 1024, &size );
    if( !data ) return FALSE;
    BOOL ok = VFS_WriteFile( to, data, size );
    FreeMemory( data );
    return ok;
}

/* INF와 드라이버 파일을 WinApps/Drivers/로 복사하고 장치에 붙인다 */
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

static void dm_run_request( DM_REQUEST* r )
{
    if( r->path[ 0 ] ) r->ok = dm_install( r );
    else
    {
        dm_update( NULL );
        r->ok = TRUE;
        sprintf( r->message, "The driver folders were searched again." );
    }
    r->doneAt = GetTickCount();
    __atomic_store_n( &r->state, 3, __ATOMIC_RELEASE );
}

/* 드라이버의 스레드가 앱에 딸리지 않도록 모든 일은 관리자 태스크가 한다 */
static BOOL dm_request( const char* path, char* message, int capacity )
{
    for( int i = 0 ; i < 4 ; i++ )
    {
        DM_REQUEST* r = &gs_requests[ i ];
        if( !__sync_bool_compare_and_swap( &r->state, 0, 1 ) ) continue;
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

BOOL DriverManager_InstallInf( const char* path, char* message, int capacity )
{
    if( !path || !path[ 0 ] || strlen( path ) >= sizeof( gs_requests[ 0 ].path ) )
    {
        Inf_CopyText( message, "The path is empty or too long.", capacity );
        return FALSE;
    }
    return dm_request( path, message, capacity );
}

BOOL DriverManager_Rescan( char* message, int capacity ) { return dm_request( "", message, capacity ); }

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

BOOL DriverManager_GetPciStatus( const pciDev_t* dev, DRIVER_STATUS* out ) { return dm_get_status( dev, NULL, out ); }
BOOL DriverManager_GetUsbStatus( const usb_device_t* dev, DRIVER_STATUS* out ) { return dm_get_status( NULL, dev, out ); }

/* 앱(wifimgr.exe 등)이 장치를 직접 다루기 시작했다. 드라이버가 동작 중인 장치는 바꾸지 않는다 */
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

BOOL DriverManager_IsBootBindingDone( void ) { return gs_bootBound; }

void DriverManager_Boot( void )
{
    DriverKernel_Initialize();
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
    CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD | TASK_FLAGS_SYSTEM, 0, 0, ( QWORD )dm_task, TASK_LOADBALANCINGID );
}

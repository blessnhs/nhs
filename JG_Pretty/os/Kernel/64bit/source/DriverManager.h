/**
 *  file    DriverManager.h
 *  brief   드라이버 파일(.inf, .sys)로 장치를 인식하고 드라이버를 시작한다
 *
 *  DriverManager.c : 장치 목록, INF 찾기, 드라이버 선택, 시작과 제거 (플러그 앤 플레이)
 *  DriverKernel.c  : .sys 적재, 드라이버가 부르는 커널 함수 (DriverNtos.c, DriverNdis.c에 이어진다)
 *  DriverInf.c     : INF 해석
 */
/**
 *  파일 : DriverManager.h
 *
 *  전체 기능 : 드라이버 관리자의 함수와 드라이버 상태(DRIVER_STATUS)
 *    상태와 문제 번호는 장치 관리자 앱(WinApps/devmgr.c)도 같은 값을 쓴다
 */

#ifndef __DRIVERMANAGER_H__
#define __DRIVERMANAGER_H__

#include "Types.h"
#include "DriverKit.h"
#include "PCI.h"
#include "USB/usb.h"

/* 장치의 드라이버 상태. 값은 WinApps/devmgr.c와 같아야 한다 */
#define DRIVER_STATE_NONE           0       // 드라이버가 없다
#define DRIVER_STATE_KERNEL         1       // 커널에 들어 있는 드라이버가 동작한다
#define DRIVER_STATE_FILE           2       // 드라이버 파일(.sys)이 동작한다
#define DRIVER_STATE_USERMODE       3       // WinApps 프로그램이 직접 다루는 장치
#define DRIVER_STATE_NOTNEEDED      4       // 드라이버가 필요 없는 장치
#define DRIVER_STATE_ERROR          5       // 드라이버를 찾았지만 시작하지 못했다
#define DRIVER_STATE_WAITING        6       // 드라이버 폴더가 있는 디스크를 기다린다

/* Windows 장치 관리자의 문제 코드 */
#define DRIVER_PROBLEM_NONE         0
#define DRIVER_PROBLEM_START        10      // 장치를 시작할 수 없다
#define DRIVER_PROBLEM_DISABLED     22      // 사용자가 껐거나, 컴퓨터를 멈추게 해서 막았다
#define DRIVER_PROBLEM_NOTINSTALLED 28      // 드라이버가 설치되지 않았다
#define DRIVER_PROBLEM_ADD          31      // 드라이버가 장치를 받지 않았다
#define DRIVER_PROBLEM_ENTRY        37      // DriverEntry가 실패했다
#define DRIVER_PROBLEM_LOAD         39      // 드라이버 파일이 없거나 손상되었다

typedef struct
{
    DWORD state, problem, ntStatus;
    char  desc[ 80 ], provider[ 48 ], driverVer[ 32 ];
    char  infPath[ 128 ], sysPath[ 128 ];
    char  service[ 32 ], matchedId[ 64 ];
    char  detail[ 160 ];
} DRIVER_STATUS;

/* DriverManager.c */
void DriverManager_Boot( void );                // VFS_Initialize() 다음에 한 번 부른다
BOOL DriverManager_IsBootBindingDone( void );
BOOL IsBootDevicesReady( void );            // Main.c: 부팅 때 있던 디스크와 장치를 모두 찾았다
BOOL DriverManager_GetPciStatus( const pciDev_t* dev, DRIVER_STATUS* out );
BOOL DriverManager_GetUsbStatus( const usb_device_t* dev, DRIVER_STATUS* out );
BOOL DriverManager_SetUserMode( const char* hwId, const char* app, const char* desc );
BOOL DriverManager_InstallInf( const char* path, char* message, int capacity );
BOOL DriverManager_Rescan( char* message, int capacity );
#define DRIVER_CONTROL_ENABLE       1       // 막았거나 끈 드라이버를 다시 켠다
#define DRIVER_CONTROL_DISABLE      2
#define DRIVER_CONTROL_REMOVE       3       // 멈추고 파일을 지운다
BOOL DriverManager_Control( int op, const char* infPath, char* message, int capacity );
const pciDev_t* DriverManager_GetPci( const DEVICE_OBJECT* pdo );       // PCI 장치가 아니면 NULL
ULONG DriverManager_ConfigSpace( const DEVICE_OBJECT* pdo, ULONG offset, PVOID buffer, ULONG length, BOOL write );
const char* DriverManager_GetParams( const DEVICE_OBJECT* pdo );        // INF가 정한 장치의 설정. 없으면 NULL
usb_device_t* DriverManager_AcquireUsb( const DEVICE_OBJECT* pdo );     // usb_releaseDevice()로 돌려준다

/* DriverKernel.c */
typedef struct DRIVER_IMAGE
{
    BOOL             used;
    int              users;             // 이 드라이버를 쓰는 장치 수
    volatile int     threads;           // 드라이버가 만든 스레드 수
    char             path[ 128 ];
    const char*      name;              // path의 파일 이름
    void*            raw;
    BYTE*            base;
    DWORD            size;
    DRIVER_OBJECT    object;
    DRIVER_EXTENSION extension;
    WCHAR            objectName[ 80 ];
    WCHAR            registryPath[ 128 ];
} DRIVER_IMAGE;

void          DriverKernel_Initialize( void );
DRIVER_IMAGE* DriverKernel_Load( const char* path, const char* service, DRIVER_STATUS* status );
NTSTATUS      DriverKernel_AddDevice( DRIVER_IMAGE* image, DEVICE_OBJECT* pdo );
void          DriverKernel_Release( DRIVER_IMAGE* image );
NTSTATUS      DriverKernel_CallPnp( DEVICE_OBJECT* pdo, UCHAR minor, CM_RESOURCE_LIST* resources );
BOOL          DriverKernel_ResolveAddress( QWORD address, char* out, int capacity );
BOOL          DriverKernel_OwnsNetwork( const void* netif );
void          DriverKernel_CompleteRequest( IRP* irp, NTSTATUS status );

/* 무선랜 어댑터 (JG_Wlan... API, Win32API.c). 값은 WinApps/jgwlan.h와 같아야 한다 */
typedef struct
{
    BYTE mac[ 6 ], bands, streams;
    char name[ 32 ];
} DRIVER_WLAN_INFO;

BOOL          DriverKernel_WlanGetInfo( DWORD index, DRIVER_WLAN_INFO* out );
NTSTATUS      DriverKernel_WlanControl( DWORD index, const JG_WLAN_REQUEST* request );
BOOL          DriverKernel_WlanSend( DWORD index, const void* frame, DWORD length );
int           DriverKernel_WlanReceive( DWORD index, BYTE* buffer, DWORD capacity, DWORD timeoutMs );

#endif /*__DRIVERMANAGER_H__*/

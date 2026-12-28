/**
 *  file    ConsoleShell.c
 *  date    2009/01/31
 *  author  kkamagui 
 *          Copyright(c)2008 All rights reserved by kkamagui
 */
/**
 *  파일 : ConsoleShell.c
 *
 *  전체 기능 : 콘솔 셸. 콘솔 창에서 입력한 명령을 찾아 실행한다
 *    맨 위의 gs_vstCommandTable에 명령 이름, 도움말, 처리 함수가 있다. 새 명령은 이 표에 한 줄을 더하면 된다
 *    디스크, 네트워크, USB, Windows 프로그램 실행(winexec) 등을 시험하는 명령이 많다
 *
 *  이 파일을 쓰는 곳 : GUITask.c, Main.c
 */

#include "ConsoleShell.h"
#include "Console.h"
#include "Keyboard.h"
#include "Utility.h"
#include "PIT.h"
#include "RTC.h"
#include "AssemblyUtility.h"
#include "Task.h"
#include "Synchronization.h"
#include "DynamicMemory.h"
#include "HardDisk.h"
#include "SerialPort.h"
#include "MPConfigurationTable.h"
#include "LocalAPIC.h"
#include "MultiProcessor.h"
#include "IOAPIC.h"
#include "InterruptHandler.h"
#include "VBE.h"
#include "SystemCall.h"
#include "Loader.h"
#include "STORAGE/usb_msd.h"
#include "RAMDisk.h"
#include "Utility.h"
#include "FAT32/fat_defs.h"

#include "NETPROTOCOL/socket.h"
#include "NETPROTOCOL/if.h"
#include "NETPROTOCOL/icmp.h"
#include "NETPROTOCOL/dns.h"
#include "NETPROTOCOL/http.h"
#include "MODULE/ftp.h"
#include "FS/vfs.h"
#include "WIN32/PELoader.h"
#include "VNCViewer.h"
#include "CrashDump.h"
#include "GPU/amd_si.h"
#include "USB/usb_audio.h"
#include "USB/usb_mic.h"
#include "USB/usb_video.h"
SHELLCOMMANDENTRY gs_vstCommandTable[] =
{
        { "help", "Show Help", Help },
        { "cls", "Clear Screen", Cls },
		{ "urs", "usbreadsector", UsbReadSector },
		{ "uws", "Overwrite the start of USB disk 0, ex)uws ERASE", UsbWriteSector },
		{ "ftp", "Ftp network", Ftp },
	    { "totalram", "Show Total RAM Size", ShowTotalRAMSize },
        { "shutdown", "Shutdown And Reboot OS", Shutdown },
        { "cpuspeed", "Measure Processor Speed", MeasureProcessorSpeed },
        { "date", "Show Date And Time", ShowDateAndTime },
        { "changepriority", "Change Task Priority, ex)changepriority 1(ID) 2(Priority)",
                ChangeTaskPriority },
        { "tasklist", "Show Task List", ShowTaskList },
        { "killtask", "End Task, ex)killtask 1(ID) or 0xffffffff(All Task)", KillTask },
        { "cpuload", "Show Processor Load", CPULoad },
        { "showmatrix", "Show Matrix Screen", ShowMatrix },
        { "dynamicmeminfo", "Show Dyanmic Memory Information", ShowDyanmicMemoryInformation },
        { "hddinfo", "Show HDD Information", ShowHDDInformation },
        { "readsector", "Read HDD Sector, ex)readsector 0(LBA) 10(count)", 
                ReadSector },
        { "writesector", "Overwrite HDD Sector, ex)writesector 0(LBA) 10(count) ERASE", 
                WriteSector },
        { "mounthdd", "Mount HDD", MountHDD },
        { "formathdd", "Erase disk 0 and format it, ex)formathdd ERASE", FormatHDD },
        { "filesysteminfo", "Show File System Information", ShowFileSystemInformation },
        { "createfile", "Create File, ex)createfile a.txt", CreateFile },
        { "del", "Delete File or Folder Recursively, ex)del C:/a.txt", VfsDeleteFileCmd },
        { "dir", "Show Directory, ex)dir C:/", VfsListDirCmd },
        { "writefile", "Write Data To File, ex) writefile a.txt", WriteDataToFile },
        { "readfile", "Read Data From File, ex) readfile a.txt", ReadDataFromFile },
        { "flush", "Flush File System Cache", FlushCache },
        { "download", "Download Data From Serial, ex) download a.txt", DownloadFile },
        { "showmpinfo", "Show MP Configuration Table Information", ShowMPConfigurationTable },
        { "showirqintinmap", "Show IRQ->INITIN Mapping Table", ShowIRQINTINMappingTable },
        { "showintproccount", "Show Interrupt Processing Count", ShowInterruptProcessingCount },
        { "changeaffinity", "Change Task Affinity, ex)changeaffinity 1(ID) 0xFF(Affinity)",
                ChangeTaskAffinity },
        { "vbemodeinfo", "Show VBE Mode Information", ShowVBEModeInfo },
        { "testsystemcall", "Test System Call Operation", TestSystemCall },
        { "exec", "Execute Application Program, ex)exec a.elf argument", 
                ExecuteApplicationProgram },
        { "installpackage", "Install Package To HDD", InstallPackage },
		{"mkdir","Create Directory, ex) mkdir C:/docs",VfsCreateDirCmd},
		{"ping","Ping IPv4/IPv6 host, ex) ping 10.0.2.2 or ping fec0::2",Ping},
		{"ifconfig","Show IPv4/IPv6 Network Interfaces & Stats",IfConfig},
		{"nettest","Test IPv4/IPv6 ICMP, UDP, TCP & Dual-Stack, ex) nettest 10.0.2.2 fec0::2 9000",NetTest},
		{"cat","cat file",Cat},
		{"svr","svr",SVR},
		{"usbinfo","USB device manager, or usbinfo eject E:",ShowUSBInfo},
		{"amdtest","Test the DMA engine of a Radeon HD 7850, amdtest 3d: start the 3D engine and draw, amdtest clock",AmdTestCmd},
		{"usbaudio","Show/Test USB Audio (UAC) Device, ex) usbaudio beep, usbaudio mic (5 seconds)",UsbAudioCmd},
		{"usbcam","Show USB Video / UVC Webcam Info & Formats",UsbCamCmd},
		{"drives","Show NTFS/exFAT/FAT32 Mounted Volumes",ShowDrives},
		{"rescan","Rescan SATA/IDE/USB Drives and Partitions",RescanDrives},
		{"ls","List Directory, ex) ls C:/ or ls D:/",VfsListDirCmd},
		{"vcat","Read File (NTFS/exFAT/FAT32), ex) vcat C:/README.txt",VfsReadFileCmd},
		{"write","Write Text File, ex) write C:/note.txt Hello",VfsWriteFileCmd},
		{"cp","Copy File or Folder Recursively, ex) cp C:/dir E:/dir",VfsCopyFileCmd},
		{"rm","Delete File or Folder Recursively, ex) rm C:/dir",VfsDeleteFileCmd},
		{"vmkdir","Create Directory (NTFS/exFAT/FAT32), ex) vmkdir C:/docs",VfsCreateDirCmd},
		{"winexec","Run Windows PE32 or PE32+ executable, ex) winexec D:/WinApps/hello/hello.exe",WinExecCmd},
		{"vnc","Open Remote Desktop (VNC), ex) vnc 10.0.2.2 5900",VncCmd},
		{"http","Fetch HTTP/1.1 URL and display text, ex) http http://example.com/",HttpCmd},
		{"crashtest","Raise a test exception (STOPS THIS CORE), ex) crashtest pf (de, ud, gp, pf)",CrashTestCmd},
		{"wget","Download HTTP/1.1 URL to VFS file, ex) wget http://example.com/ C:/index.html",WgetCmd},
};

//==============================================================================
//==============================================================================

/**
 *  콘솔 셸 태스크의 본문
 *
 *  기능   : 글자를 모으다가 Enter를 누르면 ExecuteCommand()로 실행한다. 콘솔 창이 닫히면 끝난다.
 *           글자 화면으로 시작했을 때는 '`'를 누르면 바탕화면을 시작한다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell()
 *  호출하는 곳 : GUIConsoleShellTask()(주소를 넘김), Main()
 *  호출하는 함수 : IsGraphicMode(), GetConsoleManager(), printf(), GetCh(), GetCursor(), PrintStringXY(), SetCursor(), ExecuteCommand(), memset(), StartWindowManager()
 */
void StartConsoleShell( void )
{
    char vcCommandBuffer[ CONSOLESHELL_MAXCOMMANDBUFFERCOUNT ];
    int iCommandBufferIndex = 0;
    BYTE bKey;
    int iCursorX, iCursorY;
    CONSOLEMANAGER* pstConsoleManager;
    BOOL bWindow = IsGraphicMode();     // 바탕화면의 콘솔 창에서 도는가
    
    // 콘솔을 관리하는 자료구조를 가져온다
    pstConsoleManager = GetConsoleManager();
    
    // 프롬프트를 출력한다
    printf( CONSOLESHELL_PROMPTMESSAGE );
    
    while( pstConsoleManager->bExit == FALSE )
    {

        bKey = GetCh();

        // 콘솔 창이 닫혔으면 끝낸다
        if( pstConsoleManager->bExit == TRUE )
        {
            break;
        }
        
        if( bKey == '`' && bWindow == FALSE )
        {
            break;
        }
        else if( bKey == KEY_BACKSPACE )
        {
            if( iCommandBufferIndex > 0 )
            {
                // Backspace : 커서를 한 칸 앞으로 옮기고 글자를 지운다
                GetCursor( &iCursorX, &iCursorY );
                PrintStringXY( iCursorX - 1, iCursorY, " " );
                SetCursor( iCursorX - 1, iCursorY );
                iCommandBufferIndex--;
            }
        }
        else if( bKey == KEY_ENTER )
        {
            printf( "\n" );
            
            if( iCommandBufferIndex > 0 )
            {
                // Enter : 모은 글자를 명령으로 실행한다
                vcCommandBuffer[ iCommandBufferIndex ] = '\0';
                ExecuteCommand( vcCommandBuffer );
            }
            
            // 프롬프트를 다시 출력하고 버퍼를 비운다
            printf( "%s", CONSOLESHELL_PROMPTMESSAGE );            
            memset( vcCommandBuffer, '\0', CONSOLESHELL_MAXCOMMANDBUFFERCOUNT );
            iCommandBufferIndex = 0;
        }
        // Shift와 Lock 키는 무시한다
        else if( ( bKey == KEY_LSHIFT ) || ( bKey == KEY_RSHIFT ) ||
                 ( bKey == KEY_CAPSLOCK ) || ( bKey == KEY_NUMLOCK ) ||
                 ( bKey == KEY_SCROLLLOCK ) )
        {
            ;
        }
        else if( bKey < 128 )
        {
            // Tab은 빈칸으로 바꾼다
            if( bKey == KEY_TAB )
            {
                bKey = ' ';
            }
            
            // 버퍼에 자리가 있을 때만 넣는다
            if( iCommandBufferIndex < CONSOLESHELL_MAXCOMMANDBUFFERCOUNT )
            {
                vcCommandBuffer[ iCommandBufferIndex++ ] = bKey;
                printf( "%c", bKey );
            }
        }
    }

    // 콘솔 창이 닫힌 것이면 태스크만 끝낸다. 창 관리자를 또 시작하면 열려 있던 창이 모두 사라진다
    if( bWindow == TRUE ) return;

    printf("Exist Console Shell");

    *( BYTE* ) VBE_STARTGRAPHICMODEFLAGADDRESS = 1;
    StartWindowManager();
}

/**
 *  명령 한 줄 실행
 *
 *  기능   : 첫 번째 빈칸 앞까지를 명령 이름으로 보고 표에서 찾는다. 없으면 'not found'를 출력한다
 *  입력   : pcCommandBuffer (const char*) - 입력한 한 줄
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand()
 *  호출하는 곳 : StartConsoleShell(), WindowManagerGUITask()
 *  호출하는 함수 : strlen(), memcmp(), printf()
 */
void ExecuteCommand( const char* pcCommandBuffer )
{
    int i, iSpaceIndex;
    int iCommandBufferLength, iCommandLength;
    int iCount;
    
    // 빈칸으로 나뉜 명령 이름의 길이를 구한다
    iCommandBufferLength = strlen( pcCommandBuffer );
    for( iSpaceIndex = 0 ; iSpaceIndex < iCommandBufferLength ; iSpaceIndex++ )
    {
        if( pcCommandBuffer[ iSpaceIndex ] == ' ' )
        {
            break;
        }
    }
    
    iCount = sizeof( gs_vstCommandTable ) / sizeof( SHELLCOMMANDENTRY );
    for( i = 0 ; i < iCount ; i++ )
    {
        iCommandLength = strlen( gs_vstCommandTable[ i ].pcCommand );
        // 길이와 내용이 모두 같으면 그 명령이다
        if( ( iCommandLength == iSpaceIndex ) &&
            ( memcmp( gs_vstCommandTable[ i ].pcCommand, pcCommandBuffer,
                       iSpaceIndex ) == 0 ) )
        {
            gs_vstCommandTable[ i ].pfFunction( pcCommandBuffer + iSpaceIndex + 1 );
            break;
        }
    }

    // 표에 없는 명령이다
    if( i >= iCount )
    {
        printf( "'%s' is not found.\n", pcCommandBuffer );
    }
}

/**
 *  인자 문자열을 하나씩 꺼낼 준비
 *
 *  입력   : pcParameter (const char*) - 인자 문자열
 *  출력   : pstList (PARAMETERLIST*) - 인자를 꺼내는 데 쓰는 자료구조
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ChangeTaskPriority() → InitializeParameter()
 *  호출하는 곳 : ChangeTaskPriority(), KillTask(), ReadSector(), WriteSector(), CreateFile(), WriteDataToFile(), ReadDataFromFile() 외 18곳
 *  호출하는 함수 : strlen()
 */
void InitializeParameter( PARAMETERLIST* pstList, const char* pcParameter )
{
    pstList->pcBuffer = pcParameter;
    pstList->iLength = strlen( pcParameter );
    pstList->iCurrentPosition = 0;
}

/**
 *  빈칸으로 나뉜 다음 인자 꺼내기
 *
 *  입력   : pstList (PARAMETERLIST*) - InitializeParameter()로 준비한 자료구조
 *  출력   : pstList (PARAMETERLIST*) - InitializeParameter()로 준비한 자료구조
 *           pcParameter (char*) - 꺼낸 인자 (받는 버퍼의 크기는 확인하지 않는다)
 *  반환   : int - 인자의 길이. 더 없으면 0
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ChangeTaskPriority() → GetNextParameter()
 *  호출하는 곳 : ChangeTaskPriority(), KillTask(), ReadSector(), WriteSector(), CreateFile(), WriteDataToFile(), ReadDataFromFile() 외 18곳
 *  호출하는 함수 : memcpy()
 */
int GetNextParameter( PARAMETERLIST* pstList, char* pcParameter )
{
    int i;
    int iLength;

    if( pstList->iLength <= pstList->iCurrentPosition )
    {
        return 0;
    }
    
    for( i = pstList->iCurrentPosition ; i < pstList->iLength ; i++ )
    {
        if( pstList->pcBuffer[ i ] == ' ' )
        {
            break;
        }
    }
    
    iLength = i - pstList->iCurrentPosition;
    memcpy( pcParameter, pstList->pcBuffer + pstList->iCurrentPosition, iLength );
    pcParameter[ iLength ] = '\0';

    pstList->iCurrentPosition += iLength + 1;
    return iLength;
}
    
//==============================================================================
//==============================================================================
/**
 *  명령 help : 모든 명령과 도움말 출력
 *
 *  기능   : 20개마다 멈추고, q를 누르면 끝낸다
 *  입력   : pcCommandBuffer (const char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Help()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), strlen(), GetCursor(), SetCursor(), GetCh()
 */
static void Help( const char* pcCommandBuffer )
{
    int i;
    int iCount;
    int iCursorX, iCursorY;
    int iLength, iMaxCommandLength = 0;
    
    
    printf( "=========================================================\n" );
    printf( "                    MINT64 Shell Help                    \n" );
    printf( "=========================================================\n" );
    
    iCount = sizeof( gs_vstCommandTable ) / sizeof( SHELLCOMMANDENTRY );

    for( i = 0 ; i < iCount ; i++ )
    {
        iLength = strlen( gs_vstCommandTable[ i ].pcCommand );
        if( iLength > iMaxCommandLength )
        {
            iMaxCommandLength = iLength;
        }
    }
    
    for( i = 0 ; i < iCount ; i++ )
    {
        printf( "%s", gs_vstCommandTable[ i ].pcCommand );
        GetCursor( &iCursorX, &iCursorY );
        SetCursor( iMaxCommandLength, iCursorY );
        printf( "  - %s\n", gs_vstCommandTable[ i ].pcHelp );

        if( ( i != 0 ) && ( ( i % 20 ) == 0 ) )
        {
            printf( "Press any key to continue... ('q' is exit) : " );
            if( GetCh() == 'q' )
            {
                printf( "\n" );
                break;
            }        
            printf( "\n" );
        }
    }
}

/**
 *  명령 cls : 화면 지우기
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Cls()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : ClearScreen(), SetCursor()
 */
static void Cls( const char* pcParameterBuffer )
{

    ClearScreen();
    SetCursor( 0, 1 );
}

/**
 *  명령 urs : USB 디스크의 처음 10섹터를 읽어 보기 (시험용)
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbReadSector()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : Sleep(), printf(), memset(), GetDisk(), usb_readSectors()
 */
static void UsbReadSector( const char* pcParameterBuffer )
{
    //ClearScreen();

	int idx = 1;
    static char buffer[1024];
	//while(1)
	{

		Sleep(10);
	    printf("UsbReadSector Called usb_msd_count %s\n",pcParameterBuffer);

	    memset(buffer,0,1024);

	    disk_t *disk = GetDisk(0);
	    if(disk == 0)
	    	return;

	    printf("disk 0 Addr = %q\n",disk);
	    printf("disk 0 Sector Size = %q\n",disk->size);
	    printf("disk 0 Sector Name = %s\n",disk->port->name);


	    int j = 0;
	    for(j = 0 ; j<10;j++)
	    {
	    	 memset(buffer,0,1024);

	    	usb_readSectors(j,buffer,1,disk);
		    printf("read buff %d\n",buffer[0]);

		    Sleep(10);
	    }

	}
}

/**
 *  FTP 클라이언트를 실행하는 태스크
 *
 *  입력   : 없음
 *  반환   : int - 항상 0
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ftp() → (태스크) ftpmain()
 *  호출하는 곳 : Ftp()(주소를 넘김)
 *  호출하는 함수 : startFtpClient()
 */
int ftpmain()
{
	startFtpClient("", "");

	return 0;
}

/**
 *  명령 usbinfo : USB 장치와 드라이브 목록, 안전하게 빼기
 *
 *  기능   : 인자가 없으면 목록을 보여 주고, "eject E:"를 주면 그 드라이브를 저장하고 뺄 수 있게 한다
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowUSBInfo()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : usb_printDeviceList(), VFS_PrintVolumes(), printf(), strlen(), memcmp(), VFS_EjectUSB()
 */
static void ShowUSBInfo( const char* pcParameterBuffer )
{
    if (!pcParameterBuffer[0])
    {
        usb_printDeviceList();
        VFS_PrintVolumes();
        printf("Safe removal: usbinfo eject <drive:>\n");
        return;
    }
    if (strlen(pcParameterBuffer) != 8 || memcmp(pcParameterBuffer, "eject ", 6) != 0 ||
        pcParameterBuffer[7] != ':')
    {
        printf("Usage: usbinfo [eject <drive:>]\n");
        return;
    }
    if (VFS_EjectUSB(pcParameterBuffer[6]))
        printf("USB drive %c: is safe to unplug.\n", pcParameterBuffer[6]);
    else
        printf("USB eject failed: drive unavailable or cache flush failed.\n");
}

/**
 *  명령 ftp : FTP 클라이언트 실행
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ftp()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : CreateTask(), ftpmain()(주소를 넘김), GetAPICID()
 */
static void Ftp( const char* pcParameterBuffer )
{

	  // [비트] 우선순위가 낮은 스레드로 만든다
	  CreateTask( TASK_FLAGS_LOW | TASK_FLAGS_THREAD , 0, 0,
	                     ( QWORD ) ftpmain, GetAPICID() );
}



/**
 *  디스크를 지우는 명령에 확인하는 말이 붙어 있는지 보기 (잘못 친 한 단어로 디스크가 지워지지 않게)
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : BOOL - 마지막 말이 ERASE면 TRUE
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD() → ConfirmErase()
 *  호출하는 곳 : UsbWriteSector(), WriteSector(), FormatHDD()
 *  호출하는 함수 : strlen(), memcmp(), printf()
 */
static BOOL ConfirmErase( const char* pcParameterBuffer )
{
    int iLength = strlen( pcParameterBuffer );
    if( iLength >= 5 && memcmp( pcParameterBuffer + iLength - 5, "ERASE", 5 ) == 0 ) return TRUE;
    printf( "This DESTROYS the data on the disk. Put ERASE at the end to do it.\n" );
    return FALSE;
}

/**
 *  명령 uws : USB 디스크의 처음 10섹터에 써 보기 (시험용)
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  주의   : 디스크 앞부분을 덮어쓰므로 파일이 있는 USB에는 쓰면 안 된다
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbWriteSector()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), memset(), GetDisk(), usb_writeSectors(), BlockDev_DropCache(), Sleep()
 */
static void UsbWriteSector( const char* pcParameterBuffer )
{
    if( ConfirmErase( pcParameterBuffer ) == FALSE ) return;

	    //ClearScreen();


	    printf("UsbWriteSector Called usb_msd_count %s\n",pcParameterBuffer);
	    static char outbuffer[1024];
	    memset(outbuffer,0,1024);

	    disk_t *disk = GetDisk(0);
	   	    if(disk == 0)
	   	    	return;

	    printf("disk 0 Addr = %q\n",disk);
	    printf("disk 0 Sector Size = %q\n",disk->size);
	    printf("disk 0 Sector Name = %s\n",disk->port->name);


	    int k;
	    for(k=0;k<10;k++)
	    {
	    	outbuffer[0] = k;
		    usb_writeSectors(k,outbuffer,1,disk);
		    BlockDev_DropCache();

		    printf("buff %s\n",outbuffer);

		    Sleep(10);

	    }
}

/**
 *  명령 totalram : 메모리 크기 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowTotalRAMSize()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), GetTotalRAMSize()
 */
static void ShowTotalRAMSize( const char* pcParameterBuffer )
{
    printf( "Total RAM Size = %d MB\n", GetTotalRAMSize() );
}

/**
 *  명령 shutdown : 키를 누르면 다시 시작
 *
 *  입력   : pcParamegerBuffer (const char*) - 쓰지 않는다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Shutdown()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), GetCh(), Reboot()
 */
static void Shutdown( const char* pcParamegerBuffer )
{
    printf( "System Shutdown Start...\n" );
    
    printf( "Cache Flush... ");
/*    if( FlushFileSystemCache() == TRUE )
    {
        printf( "Pass\n" );
    }
    else
    {
        printf( "Fail\n" );
    }
    */
    printf( "Press Any Key To Reboot PC..." );
    GetCh();
    Reboot();
}

/**
 *  명령 cpuspeed : CPU 속도 재기
 *
 *  기능   : 인터럽트를 끄고 PIT로 50ms씩 200번(10초) 기다리며 TSC가 늘어난 양을 센다
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] MeasureProcessorSpeed()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), DisableInterrupt, ReadTSC, WaitUsingDirectPIT(), InitializePIT(), EnableInterrupt
 */
static void MeasureProcessorSpeed( const char* pcParameterBuffer )
{
    int i;
    QWORD qwLastTSC, qwTotalTSC = 0;
        
    printf( "Now Measuring." );
    
    DisableInterrupt();    
    for( i = 0 ; i < 200 ; i++ )
    {
        qwLastTSC = ReadTSC();
        WaitUsingDirectPIT( MSTOCOUNT( 50 ) );
        qwTotalTSC += ReadTSC() - qwLastTSC;

        printf( "." );
    }
    InitializePIT( MSTOCOUNT( 1 ), TRUE );
    EnableInterrupt();
    
    printf( "\nCPU Speed = %d MHz\n", qwTotalTSC / 10 / 1000 / 1000 );
}

/**
 *  명령 date : 날짜와 시각 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowDateAndTime()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : ReadRTCTime(), ReadRTCDate(), printf(), ConvertDayOfWeekToString()
 */
static void ShowDateAndTime( const char* pcParameterBuffer )
{
    BYTE bSecond, bMinute, bHour;
    BYTE bDayOfWeek, bDayOfMonth, bMonth;
    WORD wYear;

    ReadRTCTime( &bHour, &bMinute, &bSecond );
    ReadRTCDate( &wYear, &bMonth, &bDayOfMonth, &bDayOfWeek );
    
    printf( "Date: %d/%d/%d %s, ", wYear, bMonth, bDayOfMonth,
             ConvertDayOfWeekToString( bDayOfWeek ) );
    printf( "Time: %d:%d:%d\n", bHour, bMinute, bSecond );
}

/**
 *  명령 changepriority : 태스크의 우선순위 바꾸기
 *
 *  입력   : pcParameterBuffer (const char*) - 태스크 ID(0x로 시작하면 16진수)와 우선순위
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ChangeTaskPriority()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), memcmp(), atoi_radix(), printf(), ChangePriority()
 */
static void ChangeTaskPriority( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcID[ 30 ];
    char vcPriority[ 30 ];
    QWORD qwID;
    BYTE bPriority;
    
    InitializeParameter( &stList, pcParameterBuffer );
    GetNextParameter( &stList, vcID );
    GetNextParameter( &stList, vcPriority );
    
    if( memcmp( vcID, "0x", 2 ) == 0 )
    {
        qwID = atoi_radix( vcID + 2, 16 );
    }
    else
    {
        qwID = atoi_radix( vcID, 10 );
    }
    
    bPriority = atoi_radix( vcPriority, 10 );
    
    printf( "Change Task Priority ID [0x%q] Priority[%d] ", qwID, bPriority );
    if( ChangePriority( qwID, bPriority ) == TRUE )
    {
        printf( "Success\n" );
    }
    else
    {
        printf( "Fail\n" );
    }
}

/**
 *  명령 tasklist : 태스크 목록 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowTaskList()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : GetOnlineProcessorCount(), GetTaskCount(), GetOnlineAPICIDByIndex(), printf(), sprintf(), strlen(), memset(), GetCh(), GetTCBInTCBPool(), GetListCount()
 */
static void ShowTaskList( const char* pcParameterBuffer )
{
    int i;
    TCB* pstTCB;
    int iCount = 0;
    int iTotalTaskCount = 0;
    char vcBuffer[ 20 ];
    int iRemainLength;
    int iProcessorCount;
    
    iProcessorCount = GetOnlineProcessorCount(); 
    
    for( i = 0 ; i < iProcessorCount ; i++ )
    {
        iTotalTaskCount += GetTaskCount( GetOnlineAPICIDByIndex( i ) );
    }
    
    printf( "================= Task Total Count [%d] =================\n", 
             iTotalTaskCount );
    
    if( iProcessorCount > 1 )
    {
        for( i = 0 ; i < iProcessorCount ; i++ )
        {
            WORD bAPIC = GetOnlineAPICIDByIndex( i );
            if( ( i != 0 ) && ( ( i % 4 ) == 0 ) )
            {
                printf( "\n" );
            }
            
            sprintf( vcBuffer, "Core %d : %d", ( int ) bAPIC, GetTaskCount( bAPIC ) );
            printf( vcBuffer );
            
            iRemainLength = 19 - strlen( vcBuffer );
            memset( vcBuffer, ' ', iRemainLength );
            vcBuffer[ iRemainLength ] = '\0';
            printf( vcBuffer );
        }
        
        printf( "\nPress any key to continue... ('q' is exit) : " );
        if( GetCh() == 'q' )
        {
            printf( "\n" );
            return ;
        }
        printf( "\n\n" );
    }
    
    for( i = 0 ; i < TASK_MAXCOUNT ; i++ )
    {
        pstTCB = GetTCBInTCBPool( i );
        // [비트] ID의 위 32비트가 0이면 빈 자리다
        if( ( pstTCB->stLink.qwID >> 32 ) != 0 )
        {
            if( ( iCount != 0 ) && ( ( iCount % 6 ) == 0 ) )
            {
                printf( "Press any key to continue... ('q' is exit) : " );
                if( GetCh() == 'q' )
                {
                    printf( "\n" );
                    break;
                }
                printf( "\n" );
            }
            
            printf( "[%d] Task ID[0x%Q], Priority[%d], Flags[0x%Q], Thread[%d]\n", 1 + iCount++,
                     pstTCB->stLink.qwID, GETPRIORITY( pstTCB->qwFlags ), 
                     pstTCB->qwFlags, GetListCount( &( pstTCB->stChildThreadList ) ) );
            printf( "    Core ID[0x%X] CPU Affinity[0x%X]\n", pstTCB->bAPICID,
                     pstTCB->bAffinity );
            printf( "    Parent PID[0x%Q], Memory Address[0x%Q], Size[0x%Q]\n",
                    pstTCB->qwParentProcessID, pstTCB->pvMemoryAddress, pstTCB->qwMemorySize );
        }
    }
}

/**
 *  명령 killtask : 태스크 끝내기
 *
 *  기능   : Windows 앱의 태스크면 앱 전체를 끝낸다. 시스템 태스크는 끝내지 않는다
 *  입력   : pcParameterBuffer (const char*) - 태스크 ID. 0xffffffff면 시스템 태스크를 뺀 모두
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] KillTask()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), memcmp(), atoi_radix(), GetTCBInTCBPool(), printf(), Win32_KillProcessOfTask(), EndTaskSafely()
 */
static void KillTask( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcID[ 30 ];
    QWORD qwID;
    TCB* pstTCB;
    int i;
    
    InitializeParameter( &stList, pcParameterBuffer );
    GetNextParameter( &stList, vcID );
    
    if( memcmp( vcID, "0x", 2 ) == 0 )
    {
        qwID = atoi_radix( vcID + 2, 16 );
    }
    else
    {
        qwID = atoi_radix( vcID, 10 );
    }
    
    if( qwID != 0xFFFFFFFF )
    {
        pstTCB = GetTCBInTCBPool( GETTCBOFFSET( qwID ) );
        qwID = pstTCB->stLink.qwID;

        // [비트] 쓰는 중인 자리이고 시스템 태스크가 아닐 때만
        if( ( ( qwID >> 32 ) != 0 ) && ( ( pstTCB->qwFlags & TASK_FLAGS_SYSTEM ) == 0x00 ) )
        {
            printf( "Kill Task ID [0x%q] ", qwID );
            if( ( Win32_KillProcessOfTask( qwID ) == TRUE ) || ( EndTaskSafely( qwID ) == TRUE ) )
            {
                printf( "Success\n" );
            }
            else
            {
                printf( "Fail\n" );
            }
        }
        else
        {
            printf( "Task does not exist or task is system task\n" );
        }
    }
    else
    {
        for( i = 0 ; i < TASK_MAXCOUNT ; i++ )
        {
            pstTCB = GetTCBInTCBPool( i );
            qwID = pstTCB->stLink.qwID;

            // [비트] 쓰는 중인 자리이고 시스템 태스크가 아닐 때만
            if( ( ( qwID >> 32 ) != 0 ) && ( ( pstTCB->qwFlags & TASK_FLAGS_SYSTEM ) == 0x00 ) )
            {
                printf( "Kill Task ID [0x%q] ", qwID );
                if( ( Win32_KillProcessOfTask( qwID ) == TRUE ) || ( EndTaskSafely( qwID ) == TRUE ) )
                {
                    printf( "Success\n" );
                }
                else
                {
                    printf( "Fail\n" );
                }
            }
        }
    }
}

/**
 *  명령 cpuload : 코어마다 사용률 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] CPULoad()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), GetOnlineProcessorCount(), GetOnlineAPICIDByIndex(), sprintf(), GetProcessorLoad(), strlen(), memset()
 */
static void CPULoad( const char* pcParameterBuffer )
{
    int i;
    char vcBuffer[ 50 ];
    int iRemainLength;
    
    printf( "================= Processor Load =================\n" ); 
    
    for( i = 0 ; i < GetOnlineProcessorCount() ; i++ )
    {
        WORD bAPIC = GetOnlineAPICIDByIndex( i );
        if( ( i != 0 ) && ( ( i % 4 ) == 0 ) )
        {
            printf( "\n" );
        }
        
        sprintf( vcBuffer, "Core %d : %d%%", ( int ) bAPIC, GetProcessorLoad( bAPIC ) );
        printf( "%s", vcBuffer );
        
        iRemainLength = 19 - strlen( vcBuffer );
        memset( vcBuffer, ' ', iRemainLength );
        vcBuffer[ iRemainLength ] = '\0';
        printf( vcBuffer );
    }
    printf( "\n" );
}

static volatile QWORD gs_qwRandomValue = 0;

/**
 *  간단한 난수
 *
 *  입력   : 없음
 *  반환   : QWORD - 다음 난수
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowMatrix() → (태스크) MatrixProcess() → kRandom()
 *  호출하는 곳 : DropCharactorThread(), MatrixProcess()
 */
QWORD kRandom( void )
{
    // [비트] 이전 값에 상수를 곱하고 더한 뒤 아래 16비트를 버린다 (선형 합동법)
    gs_qwRandomValue = ( gs_qwRandomValue * 412153 + 5571031 ) >> 16;
    return gs_qwRandomValue;
}

/**
 *  글자가 한 줄로 떨어지는 스레드 (showmatrix)
 *
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowMatrix() → (태스크) MatrixProcess() → (태스크) DropCharactorThread()
 *  호출하는 곳 : MatrixProcess()(주소를 넘김)
 *  호출하는 함수 : kRandom(), Sleep(), PrintStringXY()
 */
static void DropCharactorThread( void )
{
    int iX, iY;
    int i;
    char vcText[ 2 ] = { 0, };

    iX = kRandom() % CONSOLE_WIDTH;
    
    while( 1 )
    {
        Sleep( kRandom() % 20 );
        
        if( ( kRandom() % 20 ) < 16 )
        {
            vcText[ 0 ] = ' ';
            for( i = 0 ; i < CONSOLE_HEIGHT - 1 ; i++ )
            {
                PrintStringXY( iX, i , vcText );
                Sleep( 50 );
            }
        }        
        else
        {
            for( i = 0 ; i < CONSOLE_HEIGHT - 1 ; i++ )
            {
                vcText[ 0 ] = ( i + kRandom() ) % 128;
                PrintStringXY( iX, i, vcText );
                Sleep( 50 );
            }
        }
    }
}

/**
 *  글자 스레드 300개를 만드는 프로세스 (showmatrix)
 *
 *  기능   : 키를 누르면 끝나고 스레드도 함께 끝난다
 *  입력   : 없음
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowMatrix() → (태스크) MatrixProcess()
 *  호출하는 곳 : ShowMatrix()(주소를 넘김)
 *  호출하는 함수 : CreateTask(), DropCharactorThread()(주소를 넘김), Sleep(), kRandom(), printf(), GetCh()
 */
static void MatrixProcess( void )
{
    int i;
    
    for( i = 0 ; i < 300 ; i++ )
    {
        // [비트] 우선순위가 낮은 스레드로 만든다
        if( CreateTask( TASK_FLAGS_THREAD | TASK_FLAGS_LOW, 0, 0, 
            ( QWORD ) DropCharactorThread, TASK_LOADBALANCINGID ) == NULL )
        {
            break;
        }
        
        Sleep( kRandom() % 5 + 5 );
    }
    
    printf( "%d Thread is created\n", i );

    GetCh();
}

/**
 *  명령 showmatrix : 영화 매트릭스처럼 글자를 떨어뜨리기
 *
 *  기능   : 프로세스가 끝날 때까지 기다린다
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowMatrix()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : CreateTask(), MatrixProcess()(주소를 넘김), printf(), Sleep()
 */
static void ShowMatrix( const char* pcParameterBuffer )
{
    TCB* pstProcess;
    
    // [비트] 우선순위가 낮은 프로세스로 만든다
    pstProcess = CreateTask( TASK_FLAGS_PROCESS | TASK_FLAGS_LOW, ( void* ) 0xE00000, 0xE00000, 
                              ( QWORD ) MatrixProcess, TASK_LOADBALANCINGID );
    if( pstProcess != NULL )
    {
        printf( "Matrix Process [0x%Q] Create Success\n" );

        // [비트] 끝나면 ID의 위 32비트가 0이 된다
        while( ( pstProcess->stLink.qwID >> 32 ) != 0 )
        {
            Sleep( 100 );
        }
    }
    else
    {
        printf( "Matrix Process Create Fail\n" );
    }
}

/**
 *  명령 dynamicmeminfo : 동적 메모리 정보 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowDyanmicMemoryInformation()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : GetDynamicMemoryInformation(), printf()
 */
static void ShowDyanmicMemoryInformation( const char* pcParameterBuffer )
{
    QWORD qwStartAddress, qwTotalSize, qwMetaSize, qwUsedSize;
    
    GetDynamicMemoryInformation( &qwStartAddress, &qwTotalSize, &qwMetaSize, 
            &qwUsedSize );

    printf( "============ Dynamic Memory Information ============\n" );
    printf( "Start Address: [0x%Q]\n", qwStartAddress );
    printf( "Total Size:    [0x%Q]byte, [%d]MB\n", qwTotalSize, 
            qwTotalSize / 1024 / 1024 );
    printf( "Meta Size:     [0x%Q]byte, [%d]KB\n", qwMetaSize, 
            qwMetaSize / 1024 );
    printf( "Used Size:     [0x%Q]byte, [%d]KB\n", qwUsedSize, qwUsedSize / 1024 );
}

/**
 *  명령 hddinfo : 하드 디스크 정보 (내용이 주석 처리되어 아무 일도 하지 않는다)
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowHDDInformation()
 *  등록된 표 : gs_vstCommandTable
 */
static void ShowHDDInformation( const char* pcParameterBuffer )
{
/*    HDDINFORMATION stHDD;
    char vcBuffer[ 100 ];
    
    if( GetHDDInformation( &stHDD ) == FALSE )
    {
        printf( "HDD Information Read Fail\n" );
        return ;
    }        
    
    printf( "============ Primary Master HDD Information ============\n" );
    
    memcpy( vcBuffer, stHDD.vwModelNumber, sizeof( stHDD.vwModelNumber ) );
    vcBuffer[ sizeof( stHDD.vwModelNumber ) - 1 ] = '\0';
    printf( "Model Number:\t %s\n", vcBuffer );
    
    memcpy( vcBuffer, stHDD.vwSerialNumber, sizeof( stHDD.vwSerialNumber ) );
    vcBuffer[ sizeof( stHDD.vwSerialNumber ) - 1 ] = '\0';
    printf( "Serial Number:\t %s\n", vcBuffer );

    printf( "Head Count:\t %d\n", stHDD.wNumberOfHead );
    printf( "Cylinder Count:\t %d\n", stHDD.wNumberOfCylinder );
    printf( "Sector Count:\t %d\n", stHDD.wNumberOfSectorPerCylinder );
    
    printf( "Total Sector:\t %d Sector, %dMB\n", stHDD.dwTotalSectors, 
            stHDD.dwTotalSectors / 2 / 1024 );*/
}

/**
 *  명령 readsector : 하드 디스크 섹터를 16진수로 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 시작 섹터와 섹터 수
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ReadSector()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), atoi_radix(), AllocateMemory(), ReadHDDSector(), GetCh(), FreeMemory()
 */
static void ReadSector( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcLBA[ 50 ], vcSectorCount[ 50 ];
    DWORD dwLBA;
    int iSectorCount;
    char* pcBuffer;
    int i, j;
    BYTE bData;
    BOOL bExit = FALSE;
    
    InitializeParameter( &stList, pcParameterBuffer );
    if( ( GetNextParameter( &stList, vcLBA ) == 0 ) ||
        ( GetNextParameter( &stList, vcSectorCount ) == 0 ) )
    {
        printf( "ex) readsector 0(LBA) 10(count)\n" );
        return ;
    }
    dwLBA = atoi_radix( vcLBA, 10 );
    iSectorCount = atoi_radix( vcSectorCount, 10 );
    
    pcBuffer = AllocateMemory( iSectorCount * 512 );
    if( ReadHDDSector( TRUE, TRUE, dwLBA, iSectorCount, pcBuffer ) == iSectorCount )
    {
        printf( "LBA [%d], [%d] Sector Read Success~!!", dwLBA, iSectorCount );
        for( j = 0 ; j < iSectorCount ; j++ )
        {
            for( i = 0 ; i < 512 ; i++ )
            {
                if( !( ( j == 0 ) && ( i == 0 ) ) && ( ( i % 256 ) == 0 ) )
                {
                    printf( "\nPress any key to continue... ('q' is exit) : " );
                    if( GetCh() == 'q' )
                    {
                        bExit = TRUE;
                        break;
                    }
                }                

                if( ( i % 16 ) == 0 )
                {
                    printf( "\n[LBA:%d, Offset:%d]\t| ", dwLBA + j, i ); 
                }

                // [비트] 부호 없는 8비트 값만 남긴다
                bData = pcBuffer[ j * 512 + i ] & 0xFF;
                if( bData < 16 )
                {
                    printf( "0" );
                }
                printf( "%X ", bData );
            }
            
            if( bExit == TRUE )
            {
                break;
            }
        }
        printf( "\n" );
    }
    else
    {
        printf( "Read Fail\n" );
    }
    
    FreeMemory( pcBuffer );
}

/**
 *  명령 writesector : 하드 디스크 섹터에 시험용 값 쓰기
 *
 *  기능   : 8바이트마다 섹터 번호와 쓴 횟수를 적고, 쓴 내용을 다시 보여 준다
 *  입력   : pcParameterBuffer (const char*) - 시작 섹터와 섹터 수
 *  반환   : 없음
 *  주의   : 디스크의 내용이 지워진다
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WriteSector()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), atoi_radix(), AllocateMemory(), BlockDev_DropCache(), WriteHDDSector(), GetCh(), FreeMemory()
 */
static void WriteSector( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcLBA[ 50 ], vcSectorCount[ 50 ];
    DWORD dwLBA;
    int iSectorCount;
    char* pcBuffer;
    int i, j;
    BOOL bExit = FALSE;
    BYTE bData;
    static DWORD s_dwWriteCount = 0;

    InitializeParameter( &stList, pcParameterBuffer );
    if( ( GetNextParameter( &stList, vcLBA ) == 0 ) ||
        ( GetNextParameter( &stList, vcSectorCount ) == 0 ) )
    {
        printf( "ex) writesector 0(LBA) 10(count)\n" );
        return ;
    }
    if( ConfirmErase( pcParameterBuffer ) == FALSE || BlockDev_IdeReadOnly( TRUE, TRUE ) ) return ;
    dwLBA = atoi_radix( vcLBA, 10 );
    iSectorCount = atoi_radix( vcSectorCount, 10 );

    s_dwWriteCount++;
    
    pcBuffer = AllocateMemory( iSectorCount * 512 );
    for( j = 0 ; j < iSectorCount ; j++ )
    {
        for( i = 0 ; i < 512 ; i += 8 )
        {
            *( DWORD* ) &( pcBuffer[ j * 512 + i ] ) = dwLBA + j;
            *( DWORD* ) &( pcBuffer[ j * 512 + i + 4 ] ) = s_dwWriteCount;            
        }
    }
    
    BlockDev_DropCache();
    if( WriteHDDSector( TRUE, TRUE, dwLBA, iSectorCount, pcBuffer ) != iSectorCount )
    {
        printf( "Write Fail\n" );
        return ;
    }
    printf( "LBA [%d], [%d] Sector Write Success~!!", dwLBA, iSectorCount );

    for( j = 0 ; j < iSectorCount ; j++ )
    {
        for( i = 0 ; i < 512 ; i++ )
        {
            if( !( ( j == 0 ) && ( i == 0 ) ) && ( ( i % 256 ) == 0 ) )
            {
                printf( "\nPress any key to continue... ('q' is exit) : " );
                if( GetCh() == 'q' )
                {
                    bExit = TRUE;
                    break;
                }
            }                

            if( ( i % 16 ) == 0 )
            {
                printf( "\n[LBA:%d, Offset:%d]\t| ", dwLBA + j, i ); 
            }

            // [비트] 부호 없는 8비트 값만 남긴다
            bData = pcBuffer[ j * 512 + i ] & 0xFF;
            if( bData < 16 )
            {
                printf( "0" );
            }
            printf( "%X ", bData );
        }
        
        if( bExit == TRUE )
        {
            break;
        }
    }
    printf( "\n" );    
    FreeMemory( pcBuffer );    
}

/**
 *  명령 mounthdd : 내용이 주석 처리되어 아무 일도 하지 않는다
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] MountHDD()
 *  등록된 표 : gs_vstCommandTable
 */
static void MountHDD( const char* pcParameterBuffer )
{
/*    if( Mount() == FALSE )
    {
        printf( "HDD Mount Fail\n" );
        return ;
    }
    printf( "HDD Mount Success\n" );*/
}

/**
 *  명령 formathdd : USB 디스크를 FAT으로 포맷
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  주의   : 디스크의 내용이 모두 지워진다
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FormatHDD()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : GetDisk(), printf(), fl_format(), testMSD()
 */
static void FormatHDD( const char* pcParameterBuffer )
{
    if( ConfirmErase( pcParameterBuffer ) == FALSE ) return;

    disk_t *disk = GetDisk(0);
	if(disk == 0)
	   	return;

	printf("1.TotalSize %d sector cnt %d\n",disk->size,disk->size/512);
	fl_format(disk->size/512, "JG");

	return ;

	usb_msd_t* msd = disk->data;
	if(msd != 0)
	{
		testMSD(msd);

		printf("1.TotalSize %d \n",msd->disk.size/512);

		fl_format(msd->disk.size/512, "JG");
	}
	else
	{
		printf("2.TotalSize %d \n",disk->size/512);
		fl_format(disk->size, "JG");
	}
}

/**
 *  명령 filesysteminfo : 내용이 주석 처리되어 아무 일도 하지 않는다
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowFileSystemInformation()
 *  등록된 표 : gs_vstCommandTable
 */
static void ShowFileSystemInformation( const char* pcParameterBuffer )
{
/*    FILESYSTEMMANAGER stManager;
    
    GetFileSystemInformation( &stManager );
    
    printf( "================== File System Information ==================\n" );
    printf( "Mouted:\t\t\t\t\t %d\n", stManager.bMounted );
    printf( "Reserved Sector Count:\t\t\t %d Sector\n", stManager.dwReservedSectorCount );
    printf( "Cluster Link Table Start Address:\t %d Sector\n", 
            stManager.dwClusterLinkAreaStartAddress );
    printf( "Cluster Link Table Size:\t\t %d Sector\n", stManager.dwClusterLinkAreaSize );
    printf( "Data Area Start Address:\t\t %d Sector\n", stManager.dwDataAreaStartAddress );
    printf( "Total Cluster Count:\t\t\t %d Cluster\n", stManager.dwTotalClusterCount );*/
}

/**
 *  명령 createfile : 파일을 만들고 글 쓰기
 *
 *  입력   : pcParameterBuffer (const char*) - 파일 이름과 쓸 글
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] CreateFile()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), fl_fopen(), printf(), fl_fputs(), fl_fclose()
 */
static void CreateFile( const char* pcParameterBuffer )
{
	char name[256];
	char buffer[1024];
	PARAMETERLIST stList;

	InitializeParameter( &stList, pcParameterBuffer );
	GetNextParameter( &stList, name );
	GetNextParameter( &stList, buffer );


	void *fd = fl_fopen(name,"w");
	if(fd == 0)
	{
		printf("%s open fail\n");
		return ;
	}

	fl_fputs(buffer,fd);

	fl_fclose(fd);
}

/**
 *  명령 writefile : 키보드로 입력한 글을 파일에 쓰기
 *
 *  기능   : Enter를 세 번 이어서 누르면 끝난다
 *  입력   : pcParameterBuffer (const char*) - 파일 이름
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WriteDataToFile()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), fl_fopen(), GetCh(), fl_fwrite(), fl_fclose()
 */
static void WriteDataToFile( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcFileName[ 50 ];
    int iLength;
    FL_FILE* fp;
    int iEnterCount;
    BYTE bKey;
    
    InitializeParameter( &stList, pcParameterBuffer );
    iLength = GetNextParameter( &stList, vcFileName );
    vcFileName[ iLength ] = '\0';
    if( ( iLength > ( FILESYSTEM_MAXFILENAMELENGTH - 1 ) ) || ( iLength == 0 ) )
    {
        printf( "Too Long or Too Short File Name\n" );
        return ;
    }
    
    fp = fl_fopen( vcFileName, "w" );
    if( fp == NULL )
    {
        printf( "%s File Open Fail\n", vcFileName );
        return ;
    }
    
    iEnterCount = 0;
    while( 1 )
    {
        bKey = GetCh();
        if( bKey == KEY_ENTER )
        {
            iEnterCount++;
            if( iEnterCount >= 3 )
            {
                break;
            }
        }
        else
        {
            iEnterCount = 0;
        }
        
        printf( "%c", bKey );
        if( fl_fwrite( &bKey, 1, 1, fp ) != 1 )
        {
            printf( "File Wirte Fail\n" );
            break;
        }
    }
    
    printf( "File Create Success\n" );
    fl_fclose( fp );
}

/**
 *  명령 readfile : 파일의 글을 출력
 *
 *  기능   : 20줄마다 멈추고, q를 누르면 끝낸다
 *  입력   : pcParameterBuffer (const char*) - 파일 이름
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ReadDataFromFile()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), fl_fopen(), fl_fread(), GetCh(), fl_fclose()
 */
static void ReadDataFromFile( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcFileName[ 50 ];
    int iLength;
    FL_FILE* fp;
    int iEnterCount;
    BYTE bKey;
    
    InitializeParameter( &stList, pcParameterBuffer );
    iLength = GetNextParameter( &stList, vcFileName );
    vcFileName[ iLength ] = '\0';
    if( ( iLength > ( FILESYSTEM_MAXFILENAMELENGTH - 1 ) ) || ( iLength == 0 ) )
    {
        printf( "Too Long or Too Short File Name\n" );
        return ;
    }
    
    fp = fl_fopen( vcFileName, "r" );
    if( fp == NULL )
    {
        printf( "%s File Open Fail\n", vcFileName );
        return ;
    }
    
    iEnterCount = 0;
    while( 1 )
    {
        if( fl_fread( &bKey, 1, 1, fp ) != 1 )
        {
            break;
        }
        printf( "%c", bKey );
        
        if( bKey == KEY_ENTER )
        {
            iEnterCount++;
            
            if( ( iEnterCount != 0 ) && ( ( iEnterCount % 20 ) == 0 ) )
            {
                printf( "Press any key to continue... ('q' is exit) : " );
                if( GetCh() == 'q' )
                {
                    printf( "\n" );
                    break;
                }
                printf( "\n" );
                iEnterCount = 0;
            }
        }
    }
    fl_fclose( fp );
}

/**
 *  명령 flush : 내용이 주석 처리되어 아무 일도 하지 않는다
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] FlushCache()
 *  등록된 표 : gs_vstCommandTable
 */
static void FlushCache( const char* pcParameterBuffer )
{
/*    QWORD qwTickCount;
    
    qwTickCount = GetTickCount();
    printf( "Cache Flush... ");
    if( FlushFileSystemCache() == TRUE )
    {
        printf( "Pass\n" );
    }
    else
    {
        printf( "Fail\n" );
    }
    printf( "Total Time = %d ms\n", GetTickCount() - qwTickCount );*/
}

/**
 *  명령 download : 시리얼 포트로 파일 받기 (내용이 주석 처리되어 아무 일도 하지 않는다)
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] DownloadFile()
 *  등록된 표 : gs_vstCommandTable
 */
static void DownloadFile( const char* pcParameterBuffer )
{
 /*   PARAMETERLIST stList;
    char vcFileName[ 50 ];
    int iFileNameLength;
    DWORD dwDataLength;
    FILE* fp;
    DWORD dwReceivedSize;
    DWORD dwTempSize;
    BYTE vbDataBuffer[ SERIAL_FIFOMAXSIZE ];
    QWORD qwLastReceivedTickCount;
    
    InitializeParameter( &stList, pcParameterBuffer );
    iFileNameLength = GetNextParameter( &stList, vcFileName );
    vcFileName[ iFileNameLength ] = '\0';
    if( ( iFileNameLength > ( FILESYSTEM_MAXFILENAMELENGTH - 1 ) ) || 
        ( iFileNameLength == 0 ) )
    {
        printf( "Too Long or Too Short File Name\n" );
        printf( "ex)download a.txt\n" );
        return ;
    }
    
    ClearSerialFIFO();
    
    //==========================================================================
    //==========================================================================
    printf( "Waiting For Data Length....." );
    dwReceivedSize = 0;
    qwLastReceivedTickCount = GetTickCount();
    while( dwReceivedSize < 4 )
    {
        dwTempSize = ReceiveSerialData( ( ( BYTE* ) &dwDataLength ) +
            dwReceivedSize, 4 - dwReceivedSize );
        dwReceivedSize += dwTempSize;
        
        if( dwTempSize == 0 )
        {
            Sleep( 0 );
            
            if( ( GetTickCount() - qwLastReceivedTickCount ) > 30000 )
            {
                printf( "Time Out Occur~!!\n" );
                return ;
            }
        }
        else
        {
            qwLastReceivedTickCount = GetTickCount();
        }
    }
    printf( "[%d] Byte\n", dwDataLength );

    SendSerialData( "A", 1 );

    //==========================================================================
    //==========================================================================
    fp = fopen( vcFileName, "w" );
    if( fp == NULL )
    {
        printf( "%s File Open Fail\n", vcFileName );
        return ;
    }
    
    printf( "Data Receive Start: " );
    dwReceivedSize = 0;
    qwLastReceivedTickCount = GetTickCount();
    while( dwReceivedSize < dwDataLength )
    {
        dwTempSize = ReceiveSerialData( vbDataBuffer, SERIAL_FIFOMAXSIZE );
        dwReceivedSize += dwTempSize;

        if( dwTempSize != 0 ) 
        {
            if( ( ( dwReceivedSize % SERIAL_FIFOMAXSIZE ) == 0 ) ||
                ( ( dwReceivedSize == dwDataLength ) ) )
            {
                SendSerialData( "A", 1 );
                printf( "#" );

            }
            
            if( fwrite( vbDataBuffer, 1, dwTempSize, fp ) != dwTempSize )
            {
                printf( "File Write Error Occur\n" );
                break;
            }
            
            qwLastReceivedTickCount = GetTickCount();
        }
        else
        {
            Sleep( 0 );
            
            if( ( GetTickCount() - qwLastReceivedTickCount ) > 10000 )
            {
                printf( "Time Out Occur~!!\n" );
                break;
            }
        }
    }   

    //==========================================================================
    //==========================================================================
    if( dwReceivedSize != dwDataLength )
    {
        printf( "\nError Occur. Total Size [%d] Received Size [%d]\n", 
                 dwReceivedSize, dwDataLength );
    }
    else
    {
        printf( "\nReceive Complete. Total Size [%d] Byte\n", dwReceivedSize );
    }
    
    fclose( fp );
    FlushFileSystemCache();*/
}

/**
 *  명령 showmpinfo : 멀티프로세서 정보 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowMPConfigurationTable()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : PrintMPConfigurationTable()
 */
static void ShowMPConfigurationTable( const char* pcParameterBuffer )
{
    PrintMPConfigurationTable();
}

/**
 *  명령 showirqintinmap : IRQ와 I/O APIC 핀의 연결 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowIRQINTINMappingTable()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : PrintIRQToINTINMap()
 */
static void ShowIRQINTINMappingTable( const char* pcParameterBuffer )
{
    PrintIRQToINTINMap();
}

/**
 *  명령 showintproccount : IRQ마다 코어별 처리 횟수 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowInterruptProcessingCount()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), GetOnlineProcessorCount(), sprintf(), GetOnlineAPICIDByIndex(), strlen(), memset(), kGetInterruptManager(), GetCh()
 */
static void ShowInterruptProcessingCount( const char* pcParameterBuffer )
{
    INTERRUPTMANAGER* pstInterruptManager;
    int i;
    int j;
    int iProcessCount;
    char vcBuffer[ 20 ];
    int iRemainLength;
    int iLineCount;
    
    printf( "========================== Interrupt Count ==========================\n" );
    
    iProcessCount = GetOnlineProcessorCount();
    
    //==========================================================================
    //==========================================================================
    for( i = 0 ; i < iProcessCount ; i++ )
    {
        if( i == 0 )
        {
            printf( "IRQ Num\t\t" );
        }
        else if( ( i % 4 ) == 0 )
        {
            printf( "\n       \t\t" );
        }
        sprintf( vcBuffer, "Core %d", ( int ) GetOnlineAPICIDByIndex( i ) );
        printf( vcBuffer );
        
        iRemainLength = 15 - strlen( vcBuffer );
        memset( vcBuffer, ' ', iRemainLength );
        vcBuffer[ iRemainLength ] = '\0';
        printf( vcBuffer );
    }
    printf( "\n" );

    //==========================================================================
    //==========================================================================
    iLineCount = 0;
    pstInterruptManager = kGetInterruptManager();
    for( i = 0 ; i < INTERRUPT_MAXVECTORCOUNT ; i++ )
    {
        for( j = 0 ; j < iProcessCount ; j++ )
        {
            if( j == 0 )
            {
                if( ( iLineCount != 0 ) && ( iLineCount > 10 ) )
                {
                    printf( "\nPress any key to continue... ('q' is exit) : " );
                    if( GetCh() == 'q' )
                    {
                        printf( "\n" );
                        return ;
                    }
                    iLineCount = 0;
                    printf( "\n" );
                }
                printf( "---------------------------------------------------------------------\n" );
                printf( "IRQ %d\t\t", i );
                iLineCount += 2;
            }
            else if( ( j % 4 ) == 0 )
            {
                printf( "\n      \t\t" );
                iLineCount++;
            }
            
            sprintf( vcBuffer, "0x%Q", pstInterruptManager->vvqwCoreInterruptCount[ GetOnlineAPICIDByIndex( j ) ][ i ] );
            printf( vcBuffer );
            iRemainLength = 15 - strlen( vcBuffer );
            memset( vcBuffer, ' ', iRemainLength );
            vcBuffer[ iRemainLength ] = '\0';
            printf( vcBuffer );
        }
        printf( "\n" );
    }
}

/**
 *  명령 changeaffinity : 태스크를 실행할 코어 바꾸기
 *
 *  입력   : pcParameterBuffer (const char*) - 태스크 ID와 코어 번호 (0xFF면 아무 코어나)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ChangeTaskAffinity()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), memcmp(), atoi_radix(), printf(), ChangeProcessorAffinity()
 */
static void ChangeTaskAffinity( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcID[ 30 ];
    char vcAffinity[ 30 ];
    QWORD qwID;
    WORD bAffinity;
    
    InitializeParameter( &stList, pcParameterBuffer );
    GetNextParameter( &stList, vcID );
    GetNextParameter( &stList, vcAffinity );
    
    if( memcmp( vcID, "0x", 2 ) == 0 )
    {
        qwID = atoi_radix( vcID + 2, 16 );
    }
    else
    {
        qwID = atoi_radix( vcID, 10 );
    }
    
    if( memcmp( vcID, "0x", 2 ) == 0 )
    {
        bAffinity = atoi_radix( vcAffinity + 2, 16 );
    }
    else
    {
        bAffinity = atoi_radix( vcAffinity, 10 );
    }
    
    printf( "Change Task Affinity ID [0x%q] Affinity[0x%x] ", qwID, bAffinity );
    if( ChangeProcessorAffinity( qwID, bAffinity ) == TRUE )
    {
        printf( "Success\n" );
    }
    else
    {
        printf( "Fail\n" );
    }
}

/**
 *  명령 vbemodeinfo : 화면 모드 정보 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowVBEModeInfo()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : GetVBEModeInfoBlock(), printf()
 */
static void ShowVBEModeInfo( const char* pcParameterBuffer )
{
    VBEMODEINFOBLOCK* pstModeInfo;
    
    pstModeInfo = GetVBEModeInfoBlock();
    
    printf( "VESA %x\n", pstModeInfo->wWinGranulity );
    printf( "X Resolution: %d\n", pstModeInfo->wXResolution );
    printf( "Y Resolution: %d\n", pstModeInfo->wYResolution );
    printf( "Bits Per Pixel: %d\n", pstModeInfo->bBitsPerPixel );
    
    printf( "Red Mask Size: %d, Field Position: %d\n", pstModeInfo->bRedMaskSize, 
            pstModeInfo->bRedFieldPosition );
    printf( "Green Mask Size: %d, Field Position: %d\n", pstModeInfo->bGreenMaskSize, 
            pstModeInfo->bGreenFieldPosition );
    printf( "Blue Mask Size: %d, Field Position: %d\n", pstModeInfo->bBlueMaskSize, 
            pstModeInfo->bBlueFieldPosition );
    printf( "Physical Base Pointer: 0x%X\n", pstModeInfo->dwPhysicalBasePointer );
    
    printf( "Linear Red Mask Size: %d, Field Position: %d\n", 
            pstModeInfo->bLinearRedMaskSize, pstModeInfo->bLinearRedFieldPosition );
    printf( "Linear Green Mask Size: %d, Field Position: %d\n", 
            pstModeInfo->bLinearGreenMaskSize, pstModeInfo->bLinearGreenFieldPosition );
    printf( "Linear Blue Mask Size: %d, Field Position: %d\n", 
            pstModeInfo->bLinearBlueMaskSize, pstModeInfo->bLinearBlueFieldPosition );
}

/**
 *  명령 testsystemcall : 유저 레벨 태스크로 시스템 콜 시험
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] TestSystemCall()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : AllocateMemory(), memcpy(), SystemCallTestTask(주소를 넘김), CreateTask()
 */
static void TestSystemCall( const char* pcParameterBuffer )
{
    BYTE* pbUserMemory;
    
    pbUserMemory = AllocateMemory( 0x1000 );
    if( pbUserMemory == NULL )
    {
        return ;
    }
    
    memcpy( pbUserMemory, SystemCallTestTask, 0x1000 );
    
    // [비트] 유저 레벨 프로세스로 만든다
    CreateTask( TASK_FLAGS_USERLEVEL | TASK_FLAGS_PROCESS,
            pbUserMemory, 0x1000, ( QWORD ) pbUserMemory, TASK_LOADBALANCINGID );
}

/**
 *  명령 cat : 파일의 글을 출력 (예전 FAT32 라이브러리)
 *
 *  입력   : pcParameterBuffer (const char*) - 파일 이름
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Cat()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), fl_fopen(), printf(), fl_fgetc(), fl_fclose()
 */
static void Cat(const char* pcParameterBuffer )
{
	PARAMETERLIST stList;
	char Name[ 30 ];

	InitializeParameter( &stList, pcParameterBuffer );
	GetNextParameter( &stList, Name );

	 FL_FILE *fd = fl_fopen(Name, "r");
	 if(fd == 0)
	 {
		 printf("fail file open [%s]\n",Name);
		 return ;
	 }

	 printf("size %d %d\n",fd->filelength,fd->bytenum);

	 int i;
	 for(i=0;i<fd->filelength;i++)
		 printf("%c",fl_fgetc(fd));

	 fl_fclose(fd);

}

/**
 *  명령 svr : TCP 서버 시험
 *
 *  기능   : 포트 20001에서 접속을 하나 받아 온 데이터를 출력한다. 끝나지 않는다
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] SVR()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : netif_findbyname(), socket(), printf(), htons(), net_proto_ip_print(), bind(), accept(), memset(), recv()
 */
static void SVR(const char* pcParameterBuffer )
{

	netif_t *netif = netif_findbyname ("eth0");

	sockaddr_in serverSock;

	int ncsock;
	// Create socket
	if ((ncsock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP)) == -1) {
			printf("Cant create socket\n");
		}

	// Fill structure sockaddr_in
	// 1) Family of protocols
	serverSock.sin_family = AF_INET;
	// 2) Number of server port
	serverSock.sin_port = htons(20001);
	// 3) Setup ip address of server, where we want to connect
	serverSock.sin_addr = netif->ip;

	net_proto_ip_print(serverSock.sin_addr);

	bind(ncsock,&serverSock,sizeof(sockaddr_in));

	char buffer[1024];
	int sfd = 0;
	sockaddr_in newsd;
	socklen_t len;

	printf("svr fd id %d\n",ncsock);

	while(1)
	{
		sfd = accept(ncsock,&newsd,&len);
		printf("accept fd id %d\n",sfd);
		break;
	}

	while(1)
	{
		memset(buffer,0,1000);
		int len = recv(sfd,buffer,1000,0);

		int i;
		for( i=0;i<len;i++)
		printf("len %d [%d]\n",len,buffer[i]);
	}
	return;
}

/**
 *  명령 ping : 네트워크 연결 시험
 *
 *  기능   : IPv4 주소, IPv6 주소, 호스트 이름을 모두 받으며 네 번 보낸다
 *  입력   : pcParameterBuffer (const char*) - 주소나 이름
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] Ping()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : memset(), InitializeParameter(), GetNextParameter(), printf(), netif_findbyname(), net_proto_ipv6_convert(), net_proto_ipv6_is_v4mapped(), net_proto_ip_convert2(), GetTickCount(), net_proto_icmp_ping() 외 7개
 */
static void Ping(const char* pcParameterBuffer )
{
	PARAMETERLIST stList;
	char target_str[64];
	memset(target_str, 0, sizeof(target_str));
    InitializeParameter( &stList, pcParameterBuffer );
    if (GetNextParameter( &stList, target_str ) == 0 || target_str[0] == '\0') {
        printf ("Usage: ping <IPv4 | IPv6 | hostname>\n");
        printf ("  ex) ping 10.0.2.2\n");
        printf ("  ex) ping fec0::2\n");
        return;
    }

    netif_t *netif = netif_findbyname ("eth0");
    if (!netif) {
        printf ("ping -> network interface eth0 does not exist\n");
        return;
    }

    int has_colon = 0;
    for (int k = 0; target_str[k] != '\0'; k++) {
        if (target_str[k] == ':') {
            has_colon = 1;
            break;
        }
    }

    if (has_colon) {
        net_ipv6 target6;
        if (!net_proto_ipv6_convert (target6, target_str)) {
            printf ("ping -> invalid IPv6 address: %s\n", target_str);
            return;
        }

        net_ipv4 mapped4 = 0;
        if (net_proto_ipv6_is_v4mapped (target6, &mapped4)) {
            char v4str[20];
            net_proto_ip_convert2 (mapped4, v4str);
            printf ("PING %s (IPv4-mapped %s):\n", target_str, v4str);
            for (int i = 0; i < 4; i++) {
                unsigned long t0 = GetTickCount ();
                unsigned ret = net_proto_icmp_ping (netif, mapped4);
                if (ret)
                    printf ("  Reply from %s: seq=%d time=%dms\n", v4str, i + 1, (int) (GetTickCount () - t0));
                else
                    printf ("  Request timed out (seq=%d)\n", i + 1);
                Sleep (100);
            }
            return;
        }

        char v6str[48];
        net_proto_ipv6_format (target6, v6str, sizeof (v6str));
        printf ("PING6 %s (%s):\n", target_str, v6str);
        for (int i = 0; i < 4; i++) {
            unsigned long t0 = GetTickCount ();
            unsigned ret = net_proto_icmp6_ping (netif, target6);
            if (ret)
                printf ("  Reply from %s: seq=%d time=%dms\n", v6str, i + 1, (int) (GetTickCount () - t0));
            else
                printf ("  Request timed out (seq=%d)\n", i + 1);
            Sleep (100);
        }
        return;
    }

    net_ipv4 target4 = net_proto_ip_convert (target_str);
    if (target4 == 0 && strcmp (target_str, "0.0.0.0") != 0) {
        if (dns_cache_get (target_str, &target4, 4) != 1 &&
            dns_send_request (target_str, &target4, 4) != 1) {
            net_ipv6 target6;
            if (dns_cache_get (target_str, &target6, 16) == 1 ||
                dns_send_request (target_str, &target6, 16) == 1) {
                char v6str[48];
                net_proto_ipv6_format (target6, v6str, sizeof (v6str));
                printf ("PING6 %s (%s):\n", target_str, v6str);
                for (int i = 0; i < 4; i++) {
                    unsigned long t0 = GetTickCount ();
                    unsigned ret = net_proto_icmp6_ping (netif, target6);
                    if (ret)
                        printf ("  Reply from %s: seq=%d time=%dms\n", v6str, i + 1, (int) (GetTickCount () - t0));
                    else
                        printf ("  Request timed out (seq=%d)\n", i + 1);
                    Sleep (100);
                }
                return;
            }
            printf ("ping -> unknown host or bad IP: %s\n", target_str);
            return;
        }
    }

    char address[20];
    net_proto_ip_convert2 (target4, address);
    printf ("PING %s (%s):\n", target_str, address);

    for (int i = 0; i < 4; i++) {
        unsigned long t0 = GetTickCount ();
        unsigned ret = net_proto_icmp_ping (netif, target4);
        if (ret)
            printf ("  Reply from %s: seq=%d time=%dms\n", address, i + 1, (int) (GetTickCount () - t0));
        else
            printf ("  Request timed out (seq=%d)\n", i + 1);
        Sleep (100);
    }
}

/**
 *  명령 exec : 자체 형식(ELF) 프로그램 실행
 *
 *  입력   : pcParameterBuffer (const char*) - 파일 이름과 프로그램에 넘길 인자
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ExecuteApplicationProgram()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), ExecuteProgram()
 */
static void ExecuteApplicationProgram( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcFileName[ 512 ];
    char vcArgumentString[ 1024 ];
    QWORD qwID;
    
    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcFileName ) == 0 )
    {
        printf( "ex)exec a.elf argument\n" );
        return ;
    }  

    if( GetNextParameter( &stList, vcArgumentString ) == 0 )
    {
        vcArgumentString[ 0 ] = '\0';
    }
    
    printf( "Execute Program... File [%s], Argument [%s]\n", vcFileName, 
            vcArgumentString );
    
    qwID = ExecuteProgram( vcFileName, vcArgumentString, TASK_LOADBALANCINGID );
    printf( "Task ID = 0x%Q\n", qwID );
}

/**
 *  명령 installpackage : 커널 이미지 뒤에 붙은 응용프로그램 묶음을 디스크에 풀기
 *
 *  기능   : 예전 부트로더(플로피 이미지)에서만 쓸 수 있다
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] InstallPackage()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), memcmp(), fl_fopen(), fl_fwrite(), fl_fclose()
 */
static void InstallPackage( const char* pcParameterBuffer )
{
    PACKAGEHEADER* pstHeader;
    PACKAGEITEM* pstItem;
    WORD wKernelTotalSectorCount;
    int i;
    FL_FILE* fp;
    QWORD qwDataAddress;

    printf( "Package Install Start...\n" );

    wKernelTotalSectorCount = *( ( WORD* ) 0x7C05 );

    pstHeader = ( PACKAGEHEADER* ) ( ( QWORD ) 0x10000 + wKernelTotalSectorCount * 512 );

    if( memcmp( pstHeader->vcSignature, PACKAGESIGNATURE,
                 sizeof( pstHeader->vcSignature ) ) != 0 )
    {
        printf( "Package Signature Fail\n" );
        return ;
    }

    //--------------------------------------------------------------------------
    //--------------------------------------------------------------------------
    qwDataAddress = ( QWORD ) pstHeader + pstHeader->dwHeaderSize;
    pstItem = pstHeader->vstItem;

    for( i = 0 ; i < pstHeader->dwHeaderSize / sizeof( PACKAGEITEM ) ; i++ )
    {
        printf( "[%d] file: %s, size: %d Byte\n", i + 1, pstItem[ i ].vcFileName,
                 pstItem[ i ].dwFileLength );

        fp = fl_fopen( pstItem[ i ].vcFileName, "w" );
        if( fp == NULL )
        {
            printf( "%s File Create Fail\n" );
            return ;
        }

        if( fl_fwrite( ( BYTE* ) qwDataAddress, 1, pstItem[ i ].dwFileLength, fp ) !=
                pstItem[ i ].dwFileLength )
        {
            printf( "Write Fail\n" );

            fl_fclose( fp );
           // FlushFileSystemCache();

            return ;
        }

        fl_fclose( fp );

        qwDataAddress += pstItem[ i ].dwFileLength;
    }

    printf( "Package Install Complete\n" );

   // FlushFileSystemCache();
}


/**
 *  명령 drives : 드라이브 목록 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] ShowDrives()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : VFS_PrintVolumes()
 */
static void ShowDrives( const char* pcParameterBuffer )
{
    VFS_PrintVolumes();
}

/**
 *  명령 rescan : 디스크와 파티션 다시 찾기
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] RescanDrives()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : printf(), VFS_RescanAll(), VFS_PrintVolumes()
 */
static void RescanDrives( const char* pcParameterBuffer )
{
    printf( "Rescanning SATA / IDE / USB storage drives...\n" );
    VFS_RescanAll();
    VFS_PrintVolumes();
}

/**
 *  명령 ls : 폴더 안의 파일 목록 (모든 파일 시스템)
 *
 *  입력   : pcParameterBuffer (const char*) - 경로. 없으면 기본 드라이브
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsListDirCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), sprintf(), VFS_GetDefaultDriveLetter(), VFS_ListDirAll(), printf(), FreeMemory()
 */
static void VfsListDirCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcPath[ VFS_MAX_PATH ];
    VFS_DIRENTRY* entries;
    int count, i;

    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcPath ) == 0 )
    {
        sprintf( vcPath, "%c:/", VFS_GetDefaultDriveLetter() );
    }

    entries = VFS_ListDirAll( vcPath, &count );
    if( !entries )
    {
        printf( "Cannot open directory: %s\n", vcPath );
        return;
    }

    printf( "Directory of %s (%d items)\n", vcPath, count );
    for( i = 0; i < count; i++ )
    {
        if( entries[ i ].isDir )
            printf( "  <DIR>        %s\n", entries[ i ].name );
        else
            printf( "  %d bytes     %s\n", ( int ) entries[ i ].size, entries[ i ].name );
    }
    FreeMemory( entries );
}

/**
 *  명령 vcat : 파일의 글을 출력 (64KB까지)
 *
 *  입력   : pcParameterBuffer (const char*) - 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsReadFileCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), AllocateMemory(), memset(), VFS_ReadFile(), FreeMemory()
 */
static void VfsReadFileCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcPath[ VFS_MAX_PATH ];
    BYTE* buf;
    QWORD bytesRead = 0;

    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcPath ) == 0 )
    {
        printf( "Usage: vcat <path>  (ex: vcat C:/README.txt)\n" );
        return;
    }

    buf = ( BYTE* ) AllocateMemory( 65536 );
    if( !buf )
    {
        printf( "Memory allocation failed.\n" );
        return;
    }
    memset( buf, 0, 65536 );

    if( !VFS_ReadFile( vcPath, buf, 65535, &bytesRead ) )
    {
        printf( "Read failed: %s\n", vcPath );
        FreeMemory( buf );
        return;
    }

    buf[ bytesRead ] = '\0';
    printf( "%s\n", ( char* ) buf );
    FreeMemory( buf );
}

/**
 *  명령 write : 글을 파일에 쓰기
 *
 *  입력   : pcParameterBuffer (const char*) - 경로와 쓸 글
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsWriteFileCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), VFS_WriteFile(), strlen()
 */
static void VfsWriteFileCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcPath[ VFS_MAX_PATH ];
    const char* pText;

    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcPath ) == 0 )
    {
        printf( "Usage: write <path> <text...>\n" );
        return;
    }

    pText = pcParameterBuffer + stList.iCurrentPosition;
    while( *pText == ' ' ) pText++;

    if( VFS_WriteFile( vcPath, pText, strlen( pText ) ) )
        printf( "Wrote %d bytes to %s\n", ( int ) strlen( pText ), vcPath );
    else
        printf( "Write failed: %s\n", vcPath );
}

/**
 *  명령 cp : 파일이나 폴더 복사
 *
 *  입력   : pcParameterBuffer (const char*) - 원본 경로와 대상 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsCopyFileCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), VFS_CopyRecursive()
 */
static void VfsCopyFileCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcSrc[ VFS_MAX_PATH ];
    char vcDst[ VFS_MAX_PATH ];
    int files = 0, dirs = 0;

    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcSrc ) == 0 ||
        GetNextParameter( &stList, vcDst ) == 0 )
    {
        printf( "Usage: cp <srcPath> <dstPath>  (supports files & folders recursively)\n" );
        return;
    }

    if( VFS_CopyRecursive( vcSrc, vcDst, &files, &dirs ) )
        printf( "Copied (%d dirs, %d files): %s -> %s\n", dirs, files, vcSrc, vcDst );
    else
        printf( "Copy failed: %s -> %s\n", vcSrc, vcDst );
}

/**
 *  명령 rm : 파일이나 폴더 지우기 (폴더 안의 것도 모두)
 *
 *  입력   : pcParameterBuffer (const char*) - 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsDeleteFileCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), VFS_DeleteRecursive()
 */
static void VfsDeleteFileCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcPath[ VFS_MAX_PATH ];
    int files = 0, dirs = 0;

    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcPath ) == 0 )
    {
        printf( "Usage: rm <path>  (supports files & folders recursively)\n" );
        return;
    }

    if( VFS_DeleteRecursive( vcPath, &files, &dirs ) )
        printf( "Deleted (%d dirs, %d files): %s\n", dirs, files, vcPath );
    else
        printf( "Delete failed: %s\n", vcPath );
}

/**
 *  명령 vmkdir : 폴더 만들기 (모든 파일 시스템)
 *
 *  입력   : pcParameterBuffer (const char*) - 경로
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VfsCreateDirCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), VFS_CreateDir()
 */
static void VfsCreateDirCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcPath[ VFS_MAX_PATH ];

    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcPath ) == 0 )
    {
        printf( "Usage: vmkdir <path>  (ex: vmkdir C:/docs)\n" );
        return;
    }

    if( VFS_CreateDir( vcPath ) )
        printf( "Created directory: %s\n", vcPath );
    else
        printf( "Create directory failed: %s\n", vcPath );
}

/**
 *  명령 ifconfig : 네트워크 카드와 주소 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] IfConfig()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : iflist_display()
 */
static void IfConfig( const char* pcParameterBuffer )
{
    (void) pcParameterBuffer;
    iflist_display();
}

/**
 *  명령 nettest : 네트워크 일곱 가지 시험
 *
 *  기능   : IPv4와 IPv6의 ping, UDP, TCP와 하나의 소켓으로 둘 다 받는 방식을 시험한다. 상대 PC에 시험용 서버가 있어야 한다
 *  입력   : pcParameterBuffer (const char*) - IPv4 주소, IPv6 주소, 포트 (없으면 10.0.2.2, fec0::2, 9000)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] NetTest()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), strcpy(), atoi(), netif_findbyname(), printf(), net_proto_ip_convert(), net_proto_ipv6_convert(), GetTickCount(), net_proto_icmp_ping() 외 15개
 */
static void NetTest( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char v4_host[32];
    char v6_host[64];
    char port_str[16];
    int port = 9000;
    int passed = 0;
    int total = 7;

    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, v4_host ) == 0 )
        strcpy( v4_host, "10.0.2.2" );
    if( GetNextParameter( &stList, v6_host ) == 0 )
        strcpy( v6_host, "fec0::2" );
    if( GetNextParameter( &stList, port_str ) != 0 )
        port = atoi( port_str );
    if( port <= 0 || port > 65535 )
        port = 9000;

    netif_t *netif = netif_findbyname( "eth0" );
    if( !netif )
    {
        printf( "nettest -> eth0 not found!\n" );
        return;
    }

    net_ipv4 ip4 = net_proto_ip_convert( v4_host );
    net_ipv6 ip6;
    net_proto_ipv6_convert( ip6, v6_host );

    printf( "=== JG OS Dual-Stack Network Test (v4=%s, v6=%s, port=%d) ===\n", v4_host, v6_host, port );

    /* 1. ICMPv4 Ping */
    {
        unsigned long t0 = GetTickCount();
        unsigned ok = net_proto_icmp_ping( netif, ip4 );
        printf( "[1/7] ICMPv4 Ping %s ... %s (%dms)\n", v4_host, ok ? "PASS" : "FAIL", (int)(GetTickCount() - t0) );
        if( ok ) passed++;
    }

    /* 2. ICMPv6 Ping + NDP */
    {
        unsigned long t0 = GetTickCount();
        unsigned ok = net_proto_icmp6_ping( netif, ip6 );
        printf( "[2/7] ICMPv6 Ping %s ... %s (%dms)\n", v6_host, ok ? "PASS" : "FAIL", (int)(GetTickCount() - t0) );
        if( ok ) passed++;
    }

    /* 3. UDPv4 sendto / recvfrom (protocol=0 inference test) */
    {
        int ok = 0;
        int fd = socket( AF_INET, SOCK_DGRAM, 0 );
        if( fd >= 0 )
        {
            sockaddr_in sa, from;
            memset( &sa, 0, sizeof(sa) );
            sa.sin_family = AF_INET;
            sa.sin_port = htons( (unsigned short)port );
            sa.sin_addr = ip4;

            char msg[] = "HELLO_UDPV4_JGOS";
            char rx[64];
            memset( rx, 0, sizeof(rx) );
            if( sendto( fd, msg, strlen(msg), 0, (sockaddr *)&sa, sizeof(sa) ) > 0 )
            {
                int r = recvfrom( fd, rx, sizeof(rx) - 1, 0, (sockaddr *)&from, sizeof(from) );
                if( r > 0 && strcmp( rx, msg ) == 0 )
                    ok = 1;
            }
            sclose( fd );
        }
        printf( "[3/7] UDPv4 Echo %s:%d ... %s\n", v4_host, port, ok ? "PASS" : "FAIL" );
        if( ok ) passed++;
    }

    /* 4. UDPv6 sendto / recvfrom */
    {
        int ok = 0;
        int fd = socket( AF_INET6, SOCK_DGRAM, 0 );
        if( fd >= 0 )
        {
            sockaddr_in6 sa6, from6;
            memset( &sa6, 0, sizeof(sa6) );
            sa6.sin6_family = AF_INET6;
            sa6.sin6_port = htons( (unsigned short)port );
            memcpy( sa6.sin6_addr, ip6, sizeof(net_ipv6) );

            char msg[] = "HELLO_UDPV6_JGOS";
            char rx[64];
            memset( rx, 0, sizeof(rx) );
            if( sendto( fd, msg, strlen(msg), 0, (sockaddr *)&sa6, sizeof(sa6) ) > 0 )
            {
                int r = recvfrom( fd, rx, sizeof(rx) - 1, 0, (sockaddr *)&from6, sizeof(from6) );
                if( r > 0 && strcmp( rx, msg ) == 0 )
                    ok = 1;
            }
            sclose( fd );
        }
        printf( "[4/7] UDPv6 Echo [%s]:%d ... %s\n", v6_host, port, ok ? "PASS" : "FAIL" );
        if( ok ) passed++;
    }

    /* 5. TCPv4 connect / send / recv / sclose */
    {
        int ok = 0;
        int fd = socket( AF_INET, SOCK_STREAM, 0 );
        if( fd >= 0 )
        {
            sockaddr_in sa;
            memset( &sa, 0, sizeof(sa) );
            sa.sin_family = AF_INET;
            sa.sin_port = htons( (unsigned short)port );
            sa.sin_addr = ip4;

            if( connect( fd, (sockaddr *)&sa, sizeof(sa) ) == 0 )
            {
                char msg[] = "HELLO_TCPV4_JGOS";
                char rx[64];
                memset( rx, 0, sizeof(rx) );
                if( send( fd, msg, strlen(msg), 0 ) > 0 )
                {
                    int r = recv( fd, rx, sizeof(rx) - 1, 0 );
                    if( r > 0 && strcmp( rx, msg ) == 0 )
                        ok = 1;
                }
            }
            sclose( fd );
        }
        printf( "[5/7] TCPv4 Echo %s:%d ... %s\n", v4_host, port, ok ? "PASS" : "FAIL" );
        if( ok ) passed++;
    }

    /* 6. TCPv6 connect / send / recv / sclose */
    {
        int ok = 0;
        int fd = socket( AF_INET6, SOCK_STREAM, 0 );
        if( fd >= 0 )
        {
            sockaddr_in6 sa6;
            memset( &sa6, 0, sizeof(sa6) );
            sa6.sin6_family = AF_INET6;
            sa6.sin6_port = htons( (unsigned short)port );
            memcpy( sa6.sin6_addr, ip6, sizeof(net_ipv6) );

            if( connect( fd, (sockaddr *)&sa6, sizeof(sa6) ) == 0 )
            {
                char msg[] = "HELLO_TCPV6_JGOS";
                char rx[64];
                memset( rx, 0, sizeof(rx) );
                if( send( fd, msg, strlen(msg), 0 ) > 0 )
                {
                    int r = recv( fd, rx, sizeof(rx) - 1, 0 );
                    if( r > 0 && strcmp( rx, msg ) == 0 )
                        ok = 1;
                }
            }
            sclose( fd );
        }
        printf( "[6/7] TCPv6 Echo [%s]:%d ... %s\n", v6_host, port, ok ? "PASS" : "FAIL" );
        if( ok ) passed++;
    }

    /* 7. Dual-Stack AF_INET6 socket connecting to IPv4-mapped ::ffff:<v4_host> */
    {
        int ok = 0;
        char mapped_str[48];
        sprintf( mapped_str, "::ffff:%s", v4_host );

        int fd = socket( AF_INET6, SOCK_STREAM, 0 );
        if( fd >= 0 )
        {
            sockaddr_in6 sa6;
            memset( &sa6, 0, sizeof(sa6) );
            sa6.sin6_family = AF_INET6;
            sa6.sin6_port = htons( (unsigned short)port );
            if( inet_pton( AF_INET6, mapped_str, sa6.sin6_addr ) == 1 )
            {
                if( connect( fd, (sockaddr *)&sa6, sizeof(sa6) ) == 0 )
                {
                    char msg[] = "HELLO_DUALSTACK_V4MAPPED";
                    char rx[64];
                    memset( rx, 0, sizeof(rx) );
                    if( send( fd, msg, strlen(msg), 0 ) > 0 )
                    {
                        int r = recv( fd, rx, sizeof(rx) - 1, 0 );
                        if( r > 0 && strcmp( rx, msg ) == 0 )
                            ok = 1;
                    }
                }
            }
            sclose( fd );
        }
        printf( "[7/7] Dual-Stack %s:%d ... %s\n", mapped_str, port, ok ? "PASS" : "FAIL" );
        if( ok ) passed++;
    }

    printf( "=== NetTest Result: %d/%d PASSED ===\n", passed, total );
}

/**
 *  명령 winexec : Windows 프로그램(.exe) 실행
 *
 *  입력   : pcParameterBuffer (const char*) - 파일 경로와 프로그램에 넘길 인자
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WinExecCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), memset(), strlen(), memcpy(), Win32_ExecutePE()
 */
static void WinExecCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcPath[ 256 ];
    char vcArgs[ 256 ];
    int iLen;

    InitializeParameter( &stList, pcParameterBuffer );
    iLen = GetNextParameter( &stList, vcPath );
    if( iLen <= 0 )
    {
        printf( "Usage: winexec <path-to-exe> [args]\n" );
        printf( "Example: winexec D:/WinApps/hello/hello.exe\n" );
        printf( "         winexec D:/WinApps/wincalc/wincalc.exe\n" );
        return;
    }

    memset( vcArgs, 0, sizeof( vcArgs ) );
    if( stList.iCurrentPosition < stList.iLength )
    {
        const char* rest = stList.pcBuffer + stList.iCurrentPosition;
        while( *rest == ' ' ) rest++;
        int rlen = ( int ) strlen( rest );
        if( rlen >= ( int ) sizeof( vcArgs ) ) rlen = ( int ) sizeof( vcArgs ) - 1;
        if( rlen > 0 ) memcpy( vcArgs, rest, rlen );
        vcArgs[ rlen ] = '\0';
    }

    printf( "[Win32] Loading Windows executable: %s\n", vcPath );
    if( !Win32_ExecutePE( vcPath, vcArgs, TRUE ) )
    {
        printf( "[Win32] Execution failed: %s\n", vcPath );
    }
}

/**
 *  명령 vnc : 원격 데스크톱(VNC) 열기
 *
 *  입력   : pcParameterBuffer (const char*) - 주소와 포트 (없으면 10.0.2.2, 5900)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] VncCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), strcpy(), atoi(), printf(), LaunchVNCViewer()
 */
static void VncCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcHost[ 64 ];
    char vcPort[ 16 ];
    int iPort = 5900;

    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcHost ) <= 0 )
    {
        strcpy( vcHost, "10.0.2.2" );
    }
    if( GetNextParameter( &stList, vcPort ) > 0 )
    {
        iPort = atoi( vcPort );
        if( iPort <= 0 ) iPort = 5900;
    }

    printf( "[VNC] Launching Remote Desktop Viewer -> %s:%d\n", vcHost, iPort );
    LaunchVNCViewer( vcHost, iPort );
}

/**
 *  명령 amdtest : Radeon HD 7850 시험
 *
 *  입력   : pcParameterBuffer (const char*) - 없음 = DMA 시험, 3d = 3D 엔진으로 그리기, clock = 클럭 출력
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] AmdTestCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), strcmp(), AMD_SI_RunTest3D(), AMD_SI_ShowClock(), AMD_SI_RunTest()
 */
static void AmdTestCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcArg[ 32 ];

    InitializeParameter( &stList, pcParameterBuffer );
    int iArg = GetNextParameter( &stList, vcArg );
    if( iArg > 0 && strcmp( vcArg, "3d" ) == 0 ) AMD_SI_RunTest3D();
    else if( iArg > 0 && strcmp( vcArg, "clock" ) == 0 ) AMD_SI_ShowClock();
    else AMD_SI_RunTest();
}

/**
 *  명령 usbaudio : USB 사운드 장치 정보
 *
 *  입력   : pcParameterBuffer (const char*) - beep이면 440Hz 소리도 낸다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbAudioCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), strcmp(), USB_Audio_IsAvailable(), printf(), USB_Audio_PlayTone(), USB_Audio_PrintInfo()
 */
static void UsbAudioCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcArg[ 32 ];

    InitializeParameter( &stList, pcParameterBuffer );
    vcArg[ 0 ] = 0;
    if( GetNextParameter( &stList, vcArg ) > 0 && strcmp( vcArg, "beep" ) == 0 )
    {
        if( !USB_Audio_IsAvailable() )
        {
            printf( "[USB-Audio] No USB Audio output device connected.\n" );
            return;
        }
        printf( "[USB-Audio] Playing 440Hz test tone (120ms)...\n" );
        if( USB_Audio_PlayTone( 440, 120 ) )
            printf( "[USB-Audio] Tone sent successfully.\n" );
        else
            printf( "[USB-Audio] Tone transfer failed.\n" );
    }
    else if( strcmp( vcArg, "mic" ) == 0 )
    {
        static short vsSound[ 4096 * 2 ];
        int i, j, iCount, iListener = USB_Mic_Open();
        if( iListener < 0 ) printf( "[USB-Mic] No USB microphone, or not on a USB 3 port.\n" );
        for( i = 0 ; i < 20 && iListener >= 0 ; i++ )
        {
            DWORD dwRate = 0, dwPeak = 0, dwFrames = 0;
            Sleep( 250 );
            while( ( iCount = USB_Mic_Read( iListener, vsSound, 4096, &dwRate ) ) > 0 )
            {
                dwFrames += iCount;
                for( j = 0 ; j < iCount * 2 ; j++ )
                {
                    int iValue = vsSound[ j ] < 0 ? -vsSound[ j ] : vsSound[ j ];
                    if( ( DWORD ) iValue > dwPeak ) dwPeak = iValue;
                }
            }
            printf( "%d ", dwPeak );
            for( j = 0 ; j < ( int ) ( dwPeak / 700 ) ; j++ ) printf( "#" );
            printf( "  (%d frames, %d Hz)\n", dwFrames, dwRate );
        }
        USB_Mic_PrintInfo();
        if( iListener >= 0 ) USB_Mic_Close( iListener );
        return;
    }
    USB_Audio_PrintInfo();
    USB_Mic_PrintInfo();
}

/**
 *  명령 usbcam : USB 카메라 정보와 지원하는 형식 출력
 *
 *  입력   : pcParameterBuffer (const char*) - 명령 이름 뒤에 적은 인자 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] UsbCamCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : USB_Video_PrintInfo()
 */
static void UsbCamCmd( const char* pcParameterBuffer )
{
    (void)pcParameterBuffer;
    USB_Video_PrintInfo();
}

/**
 *  명령 http : 웹 주소의 내용 앞부분(600바이트)을 출력
 *
 *  입력   : pcParameterBuffer (const char*) - http:// 주소
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] HttpCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), HTTP_Get(), HTTP_FreeResponse()
 */
static void HttpCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcUrl[ 256 ];
    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcUrl ) <= 0 )
    {
        printf( "Usage: http <http://host[:port]/path>\n" );
        return;
    }

    HTTP_RESPONSE resp;
    printf( "[HTTP] GET %s ...\n", vcUrl );
    if( !HTTP_Get( vcUrl, &resp, 6000 ) )
    {
        printf( "[HTTP] Error: %s\n", resp.errorMsg );
        HTTP_FreeResponse( &resp );
        return;
    }
    printf( "[HTTP] Status: %d | Length: %d bytes | Type: %s\n",
            resp.statusCode, ( int ) resp.bodyLen,
            resp.contentType[ 0 ] ? resp.contentType : "unknown" );
    DWORD show = resp.bodyLen;
    if( show > 600 ) show = 600;
    for( DWORD i = 0 ; i < show ; i++ )
    {
        char ch = ( char ) resp.body[ i ];
        if( ch == '\r' ) continue;
        if( ch == '\n' || ( ch >= 0x20 && ch <= 0x7E ) ) printf( "%c", ch );
    }
    printf( "\n" );
    HTTP_FreeResponse( &resp );
}

/**
 *  명령 crashtest : 일부러 예외를 내서 기록 기능 시험
 *
 *  입력   : pcParameterBuffer (const char*) - de, ud, gp, pf 가운데 하나
 *  반환   : 없음
 *  주의   : 이 셸을 실행하던 코어가 멈춘다
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] CrashTestCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), CrashDump_Test(), printf()
 */
static void CrashTestCmd( const char* pcParameterBuffer )
{
    char vcKind[ 32 ];
    PARAMETERLIST stList;
    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcKind ) == 0 || CrashDump_Test( vcKind ) == FALSE )
        printf( "ex) crashtest pf\n  pf: bad address  gp: non-canonical address  de: divide by zero  ud: bad opcode\n"
                "  The core running this shell stops. Use it only to check the crash screen.\n" );
}

/**
 *  명령 wget : 웹 주소의 내용을 파일로 저장
 *
 *  입력   : pcParameterBuffer (const char*) - http:// 주소와 저장할 경로 (없으면 C:/download.html)
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → StartConsoleShell() → ExecuteCommand() → [gs_vstCommandTable] WgetCmd()
 *  등록된 표 : gs_vstCommandTable
 *  호출하는 함수 : InitializeParameter(), GetNextParameter(), printf(), strcpy(), HTTP_DownloadToFile()
 */
static void WgetCmd( const char* pcParameterBuffer )
{
    PARAMETERLIST stList;
    char vcUrl[ 256 ];
    char vcOut[ 128 ];
    InitializeParameter( &stList, pcParameterBuffer );
    if( GetNextParameter( &stList, vcUrl ) <= 0 )
    {
        printf( "Usage: wget <http://url> [C:/output.html]\n" );
        return;
    }
    if( GetNextParameter( &stList, vcOut ) <= 0 )
        strcpy( vcOut, "C:/download.html" );

    int status = 0;
    DWORD bytes = 0;
    char err[ 128 ];
    err[ 0 ] = '\0';
    printf( "[WGET] Downloading %s -> %s ...\n", vcUrl, vcOut );
    if( HTTP_DownloadToFile( vcUrl, vcOut, &status, &bytes, err, sizeof( err ) ) )
        printf( "[WGET] OK! HTTP %d, saved %d bytes to %s\n", status, ( int ) bytes, vcOut );
    else
        printf( "[WGET] Failed: %s\n", err[ 0 ] ? err : "unknown error" );
}

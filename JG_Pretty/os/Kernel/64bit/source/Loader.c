/**
 *  file    ApplicationLoader.c
 *  date    2009/12/26
 *  author  kkamagui
 *          Copyright(c)2008 All rights reserved by kkamagui
 *  brief   응용프로그램을 로드하여 실행하는 로더(Loader)에 관련된 함수를 정의한 소스 파일
 */
/**
 *  파일 : Loader.c
 *
 *  전체 기능 : JG OS 자체 형식의 응용프로그램(재배치 가능한 ELF64)을 읽어 실행
 *    Windows 프로그램(.exe)은 WIN32/PELoader.c가 맡는다
 *    순서 : 파일 읽기 → 섹션을 메모리에 배치 → 심볼 주소에 맞게 재배치 → 유저 레벨 태스크 만들기 → 인자 전달
 *
 *  이 파일을 쓰는 곳 : SystemCall.c, ConsoleShell.c
 */

#include "Loader.h"
#include "DynamicMemory.h"
#include "FAT32/fat_filelib.h"
/**
 *  응용프로그램을 실행
 *
 *  입력   : pcFileName (const char*) - 실행할 파일의 경로
 *           pcArgumentString (const char*) - 프로그램에 넘길 인자 문자열. 없으면 NULL
 *           bAffinity (WORD) - 실행할 코어 번호. TASK_LOADBALANCINGID면 아무 코어나
 *  반환   : QWORD - 만든 태스크의 ID, 실패하면 TASK_INVALIDID
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ExecuteProgram()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ExecuteProgram()
 *  호출하는 곳 : ExecuteApplicationProgram(), ProcessSystemCall()
 *  호출하는 함수 : fl_fopen(), printf(), AllocateMemory(), fl_fread(), fl_fclose(), FreeMemory(), LoadProgramAndRelocation(), CreateTask(), AddArgumentStringToTask()
 */
QWORD ExecuteProgram( const char* pcFileName, const char* pcArgumentString, 
        WORD bAffinity )
{
    DWORD dwFileSize;
    BYTE* pbTempFileBuffer;
    DWORD dwReadSize;
    QWORD qwEntryPointAddress;
    QWORD qwApplicationMemory;
    QWORD qwMemorySize;
    TCB* pstTask;

    FL_FILE *pstFile = fl_fopen(pcFileName,"r");
    if(pstFile == 0)
    {
    	printf("fl_fopen fail %s \n",pcFileName);
    	return TASK_INVALIDID;
    }

    dwFileSize = pstFile->filelength;

    if( dwFileSize == 0 )
    {
        printf( "%s file doesn't exist or size is zero\n", 
                pcFileName );
        return TASK_INVALIDID;
    }
    
    printf("filelength %d \n",dwFileSize);

    //--------------------------------------------------------------------------
    // 파일 전체를 저장할 수 있는 임시 버퍼를 할당 받아서 파일의 내용을 모두 저장
    //--------------------------------------------------------------------------
    // 메모리 할당
    pbTempFileBuffer = ( BYTE* ) AllocateMemory( dwFileSize );
    if( pbTempFileBuffer == NULL )
    {
        printf( "Memory %dbytes allocate fail\n", 
                 dwFileSize );
        return TASK_INVALIDID;
    }
    
    // 파일을 열어서 모두 읽어 메모리에 저장
//    pstFile = fopen( pcFileName, "r" );
    if( ( pstFile != NULL ) && 
        ( fl_fread( pbTempFileBuffer, 1, dwFileSize, pstFile ) == dwFileSize ) )
    {
    	fl_fclose( pstFile );
        printf( "%s file read success\n", pcFileName );
    }
    else
    {
        printf( "%s file read fail\n", pcFileName );
        FreeMemory( pbTempFileBuffer );
        fl_fclose( pstFile );
        return TASK_INVALIDID;
    }

    //--------------------------------------------------------------------------
    // 파일의 내용을 분석하여 섹션을 로딩하고 재배치를 수행
    //--------------------------------------------------------------------------
    if( LoadProgramAndRelocation( pbTempFileBuffer, &qwApplicationMemory, 
            &qwMemorySize, &qwEntryPointAddress ) == FALSE )
    {
        printf( "%s file is invalid application file or loading fail\n", 
                 pcFileName );
        FreeMemory( pbTempFileBuffer );
        return TASK_INVALIDID;
    }
    
    // 메모리 해제
    FreeMemory( pbTempFileBuffer );
    
    //--------------------------------------------------------------------------
    // 태스크를 생성하고 스택에 인자 문자열을 저장
    //--------------------------------------------------------------------------
    // 유저 레벨 응용프로그램 태스크 생성
    // [비트] 유저 레벨 + 프로세스 플래그로 태스크를 만든다
    pstTask = CreateTask( TASK_FLAGS_USERLEVEL | TASK_FLAGS_PROCESS, 
        ( void* ) qwApplicationMemory, qwMemorySize, qwEntryPointAddress, 
        bAffinity );
    if( pstTask == NULL )
    {
    	printf( "CreateTask fail\n" );
        FreeMemory( ( void* ) qwApplicationMemory );
        return TASK_INVALIDID;
    }
    
    // 인자 문자열 저장
    AddArgumentStringToTask( pstTask, pcArgumentString );
    
    return pstTask->stLink.qwID;
}

/**
 *  응용프로그램의 섹션을 로딩하고 재배치를 수행
 *
 *  입력   : pbFileBuffer (BYTE*) - 파일 전체를 읽은 버퍼 (섹션 주소를 적어 넣으려고 고친다)
 *  출력   : pqwApplicationMemoryAddress (QWORD*) - 프로그램을 올린 메모리의 시작
 *           pqwApplicationMemorySize (QWORD*) - 그 크기
 *           pqwEntryPointAddress (QWORD*) - 처음 실행할 주소
 *  반환   : BOOL - 성공하면 TRUE, ELF64 형식이 아니거나 메모리가 모자라면 FALSE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ExecuteProgram() → LoadProgramAndRelocation()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ExecuteProgram() → LoadProgramAndRelocation()
 *  호출하는 곳 : ExecuteProgram()
 *  호출하는 함수 : printf(), AllocateMemory(), memset(), memcpy(), Relocation()
 */
static BOOL LoadProgramAndRelocation( BYTE* pbFileBuffer, 
        QWORD* pqwApplicationMemoryAddress, QWORD* pqwApplicationMemorySize, 
        QWORD* pqwEntryPointAddress )
{
    Elf64_Ehdr* pstELFHeader;
    Elf64_Shdr* pstSectionHeader;
    Elf64_Shdr* pstSectionNameTableHeader;
    Elf64_Xword qwLastSectionSize;
    Elf64_Addr qwLastSectionAddress;
    int i;
    QWORD qwMemorySize;
    QWORD qwStackAddress;
    BYTE* pbLoadedAddress;

    //--------------------------------------------------------------------------
    // ELF 헤더 정보를 출력하고 분석에 필요한 정보를 저장
    //--------------------------------------------------------------------------
    pstELFHeader = ( Elf64_Ehdr* ) pbFileBuffer;
    pstSectionHeader = ( Elf64_Shdr* ) ( pbFileBuffer + pstELFHeader->e_shoff );
    pstSectionNameTableHeader = pstSectionHeader + pstELFHeader->e_shstrndx;

    printf( "========================= ELF Header Info =========================\n" );
    printf( "Magic Number [%c%c%c] Section Header Count [%d]\n", 
            pstELFHeader->e_ident[ 1 ], pstELFHeader->e_ident[ 2 ], 
        pstELFHeader->e_ident[ 3 ], pstELFHeader->e_shnum );
    printf( "File Type [%d]\n", pstELFHeader->e_type );
    printf( "Section Header Offset [0x%X] Size [0x%X]\n", pstELFHeader->e_shoff, 
            pstELFHeader->e_shentsize );
    printf( "Program Header Offset [0x%X] Size [0x%X]\n", pstELFHeader->e_phoff, 
            pstELFHeader->e_phentsize );
    printf( "Section Name String Table Section Index [%d]\n", pstELFHeader->e_shstrndx );
    
    // ELF의 ID와 클래스, 인코딩, 그리고 타입을 확인하여 올바른 응용프로그램인지 확인
    if( ( pstELFHeader->e_ident[ EI_MAG0 ] != ELFMAG0 ) ||
        ( pstELFHeader->e_ident[ EI_MAG1 ] != ELFMAG1 ) ||
        ( pstELFHeader->e_ident[ EI_MAG2 ] != ELFMAG2 ) ||
        ( pstELFHeader->e_ident[ EI_MAG3 ] != ELFMAG3 ) ||
        ( pstELFHeader->e_ident[ EI_CLASS ] != ELFCLASS64 ) ||
        ( pstELFHeader->e_ident[ EI_DATA ] != ELFDATA2LSB ) ||
        ( pstELFHeader->e_type != ET_REL ) )
    {
        return FALSE;
    }

    //--------------------------------------------------------------------------
    // 모든 섹션 헤더의 로딩할 메모리 어드레스를 확인하여 가장 마지막에 있는 섹션을 찾음
    // 섹션의 정보도 같이 표시
    //--------------------------------------------------------------------------
    qwLastSectionAddress = 0;
    qwLastSectionSize = 0;
    for( i = 0 ; i < pstELFHeader->e_shnum ; i++ )
    {
        // 가장 마지막 섹션인지 확인, 이 값으로 프로그램이 사용할 전체 메모리 크기를
        // 알 수 있음
        // [비트] 메모리에 올라가는 섹션(SHF_ALLOC)만 본다
        if( ( pstSectionHeader[ i ].sh_flags & SHF_ALLOC ) &&                
            ( pstSectionHeader[ i ].sh_addr >= qwLastSectionAddress ) )
        {
            qwLastSectionAddress = pstSectionHeader[ i ].sh_addr;
            qwLastSectionSize = pstSectionHeader[ i ].sh_size;
        }
    }
    
    printf( "\n========================= Load & Relocaion ========================\n" );
    // 마지막 Section의 위치 및 크기를 표시
    printf( "Last Section Address [0x%q] Size [0x%q]\n", qwLastSectionAddress,
            qwLastSectionSize );

    // 마지막 섹션의 위치로 최대 메모리 량을 계산, 4Kbyte 단위로 정렬
    // [비트] 4KB 단위로 올림한다
    qwMemorySize = ( qwLastSectionAddress + qwLastSectionSize + 0x1000 - 1 ) & 
        0xfffffffffffff000;
    printf( "Aligned Memory Size [0x%q]\n", qwMemorySize );
    
    // 응용프로그램에서 사용할 메모리를 할당
    pbLoadedAddress = ( char* ) AllocateMemory( qwMemorySize );
    if( pbLoadedAddress == NULL )
    {
        printf( "Memory allocate fail\n" );
        return FALSE;
    }
    else
    {
        printf( "Loaded Address [0x%q]\n", pbLoadedAddress ); 
    }
    
    //--------------------------------------------------------------------------
    // 파일에 있는 내용을 메모리에 복사(로딩)
    //--------------------------------------------------------------------------
    for( i = 1 ; i < pstELFHeader->e_shnum ; i++ )
    {
        // 메모리에 올릴 필요가 없는 섹션이거나 Size가 0인 Section이면 복사할 필요 없음
        // [비트] 메모리에 올리지 않는 섹션이나 빈 섹션은 건너뛴다
        if( !( pstSectionHeader[ i ].sh_flags & SHF_ALLOC ) ||
            ( pstSectionHeader[ i ].sh_size == 0 ) )
        {
            continue;
        }
        
        // 섹션 헤더에 로딩할 어드레스를 적용
        pstSectionHeader[ i ].sh_addr += ( Elf64_Addr ) pbLoadedAddress;        
        
        // .bss와 같이 SHT_NOBITS가 설정된 섹션은 파일에 데이터가 없으므로 0으로 초기화
        if( pstSectionHeader[ i ].sh_type == SHT_NOBITS)
        {
            // 응용프로그램에게 할당된 메모리를 0으로 설정
            memset( pstSectionHeader[ i ].sh_addr, 0, pstSectionHeader[ i ].sh_size );
        }
        else
        {
            // 파일 버퍼의 내용을 응용프로그램에게 할당된 메모리로 복사
            memcpy( pstSectionHeader[ i ].sh_addr, 
                    pbFileBuffer + pstSectionHeader[ i ].sh_offset,
                    pstSectionHeader[ i ].sh_size );
        }        
        printf( "Section [%x] Virtual Address [%q] File Address [%q] Size [%q]\n",
                i,
                pstSectionHeader[ i ].sh_addr, 
                pbFileBuffer + pstSectionHeader[ i ].sh_offset,
                pstSectionHeader[ i ].sh_size );
    }    
    printf( "Program load success\n" );
    
    //--------------------------------------------------------------------------
    // 재배치를 수행
    //--------------------------------------------------------------------------
    if( Relocation( pbFileBuffer ) == FALSE )
    {
        printf( "Relocation fail\n" );
        return FALSE;
    }
    else
    {
        printf( "Relocation success\n" );
    }
    
    // 응용프로그램의 어드레스와 엔트리 포인트의 어드레스를 반환
    *pqwApplicationMemoryAddress = ( QWORD ) pbLoadedAddress;
    *pqwApplicationMemorySize = qwMemorySize;
    *pqwEntryPointAddress = pstELFHeader->e_entry + ( QWORD ) pbLoadedAddress;

    return TRUE;
}
    

/**
 *  재배치를 수행
 *
 *  기능   : 섹션 헤더에는 메모리 어드레스가 할당되어 있어야 함
 *           재배치 섹션의 항목마다 "심볼 주소 + 더할 값"을 계산해 정해진 위치에 1, 2, 4, 8바이트로 써 넣는다
 *  입력   : pbFileBuffer (BYTE*) - 파일 버퍼 (섹션 헤더에 메모리 주소가 들어 있어야 한다)
 *  출력   : pbFileBuffer (BYTE*) - 파일 버퍼 (섹션 헤더에 메모리 주소가 들어 있어야 한다)
 *  반환   : BOOL - 성공하면 TRUE, 지원하지 않는 종류가 있으면 FALSE
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ExecuteProgram() → LoadProgramAndRelocation() → Relocation()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ExecuteProgram() → LoadProgramAndRelocation() → Relocation()
 *  호출하는 곳 : LoadProgramAndRelocation()
 *  호출하는 함수 : printf()
 */
static BOOL Relocation( BYTE* pbFileBuffer )
{
    Elf64_Ehdr* pstELFHeader;
    Elf64_Shdr* pstSectionHeader;
    int i;
    int j;
    int iSymbolTableIndex;
    int iSectionIndexInSymbol;
    int iSectionIndexToRelocation;
    Elf64_Addr ulOffset;
    Elf64_Xword ulInfo;
    Elf64_Sxword lAddend;
    Elf64_Sxword lResult;
    int iNumberOfBytes;
    Elf64_Rel* pstRel;
    Elf64_Rela* pstRela;
    Elf64_Sym* pstSymbolTable;
    
    // ELF 헤더와 섹션 헤더 테이블의 첫 번째 헤더를 찾음
    pstELFHeader = ( Elf64_Ehdr* ) pbFileBuffer;
    pstSectionHeader = ( Elf64_Shdr* ) ( pbFileBuffer + pstELFHeader->e_shoff );

    //--------------------------------------------------------------------------
    // 모든 섹션 헤더를 검색하여 SHT_REL 또는 SHT_RELA 타입을 가지는 섹션을 찾아 
    // 재배치를 수행
    //--------------------------------------------------------------------------
    for( i = 1 ; i < pstELFHeader->e_shnum ; i++ )
    {
        if( ( pstSectionHeader[ i ].sh_type != SHT_RELA ) && 
            ( pstSectionHeader[ i ].sh_type != SHT_REL ) )
        {
            continue;
        }

        // sh_info 필드에 재배치를 수행해야 할 섹션 헤더의 인덱스가 저장되어 있음
        iSectionIndexToRelocation = pstSectionHeader[ i ].sh_info;
        
        // sh_link에는 참고하는 심볼 테이블 섹션 헤더의 인덱스가 저장되어 있음
        iSymbolTableIndex = pstSectionHeader[ i ].sh_link;
        
        // 심볼 테이블 섹션의 첫 번째 엔트리를 저장
        pstSymbolTable = ( Elf64_Sym* ) 
            ( pbFileBuffer + pstSectionHeader[ iSymbolTableIndex ].sh_offset );

        //----------------------------------------------------------------------
        // 재배치 섹션의 엔트리를 모두 찾아 재배치를 수행 
        //----------------------------------------------------------------------
        for( j = 0 ; j < pstSectionHeader[ i ].sh_size ; )
        {
            // SHT_REL 타입
            if( pstSectionHeader[ i ].sh_type == SHT_REL )
            {
                // SHT_REL 타입은 더해야하는 값(Addend)가 없으므로 0으로 설정
                pstRel = ( Elf64_Rel* ) 
                    ( pbFileBuffer + pstSectionHeader[ i ].sh_offset + j );
                ulOffset = pstRel->r_offset;
                ulInfo = pstRel->r_info;
                lAddend = 0;

                // SHT_REL 자료구조의 크기만큼 이동
                j += sizeof( Elf64_Rel );
            }
            // SHT_RELA 타입
            else
            {
                pstRela = ( Elf64_Rela* ) 
                    ( pbFileBuffer + pstSectionHeader[ i ].sh_offset + j );
                ulOffset = pstRela->r_offset;
                ulInfo = pstRela->r_info;
                lAddend = pstRela->r_addend;

                // SHT_RELA 자료구조의 크기만큼 이동
                j += sizeof( Elf64_Rela );
            }

            // 절대 어드레스 타입(Absolute Type)의 경우는 재배치가 필요 없음
            if( pstSymbolTable[ RELOCATION_UPPER32( ulInfo ) ].st_shndx == SHN_ABS )
            {
                continue;
            }
            // 공통 타입 심볼(Common Type)의 경우는 지원하지 않으므로 오류를 표시하고 종료
            else if( pstSymbolTable[ RELOCATION_UPPER32( ulInfo ) ].st_shndx == 
                SHN_COMMON )
            {
                printf( "Common symbol is not supported\n" );
                return FALSE;
            }

            //------------------------------------------------------------------
            // 재배치 타입을 구하여 재배치를 수행할 값을 계산
            //------------------------------------------------------------------
            switch( RELOCATION_LOWER32( ulInfo ) )
            {
                // S(st_value) + A(r_addend)로 계산하는 타입
            case R_X86_64_64:
            case R_X86_64_32:
            case R_X86_64_32S:
            case R_X86_64_16:
            case R_X86_64_8:
                // 심볼이 존재하는 섹션 헤더의 인덱스
                iSectionIndexInSymbol = 
                    pstSymbolTable[ RELOCATION_UPPER32( ulInfo ) ].st_shndx;
                
                lResult = ( pstSymbolTable[ RELOCATION_UPPER32( ulInfo ) ].st_value + 
                    pstSectionHeader[ iSectionIndexInSymbol ].sh_addr ) + lAddend;
                break;

                // S(st_value) + A(r_addend) - P(r_offset)로 계산하는 타입
            case R_X86_64_PC32:
            case R_X86_64_PC16:
            case R_X86_64_PC8:
            case R_X86_64_PC64:
                // 심볼이 존재하는 섹션 헤더의 인덱스
                iSectionIndexInSymbol = 
                    pstSymbolTable[ RELOCATION_UPPER32( ulInfo ) ].st_shndx;
                
                lResult = ( pstSymbolTable[ RELOCATION_UPPER32( ulInfo ) ].st_value + 
                    pstSectionHeader[ iSectionIndexInSymbol ].sh_addr ) + lAddend - 
                    ( ulOffset + pstSectionHeader[ iSectionIndexToRelocation ].sh_addr );
                break;

                // B(sh_addr) + A(r_ddend)로 계산하는 타입
            case R_X86_64_RELATIVE:
                lResult = pstSectionHeader[ i ].sh_addr + lAddend;
                break;
                
                // Z(st_size) + A(r_addend)로 계산하는 타입
            case R_X86_64_SIZE32:
            case R_X86_64_SIZE64:
                lResult = pstSymbolTable[ RELOCATION_UPPER32( ulInfo ) ].st_size +
                    lAddend;
                break;

                // 그 외의 경우는 지원하지 않으므로 오류를 표시하고 종료
            default:
                printf( "Unsupported relocation type [%X]\n", 
                         RELOCATION_LOWER32( ulInfo ) );
                return FALSE;
                break;
            }

            //------------------------------------------------------------------
            // 재배치 타입으로 적용할 범위를 계산
            //------------------------------------------------------------------
            switch( RELOCATION_LOWER32( ulInfo ) )
            {
                // 64비트 크기
            case R_X86_64_64:
            case R_X86_64_PC64:
            case R_X86_64_SIZE64:
                iNumberOfBytes = 8;
                break;

                // 32비트 크기
            case R_X86_64_PC32:
            case R_X86_64_32:
            case R_X86_64_32S:
            case R_X86_64_SIZE32:
                iNumberOfBytes = 4;
                break;

                // 16비트 크기
            case R_X86_64_16:
            case R_X86_64_PC16:
                iNumberOfBytes = 2;
                break;

                // 8비트 크기
            case R_X86_64_8:
            case R_X86_64_PC8:
                iNumberOfBytes = 1;
                break;

                // 기타 타입은 오류를 표시하고 종료 
            default:
                printf( "Unsupported relocation type [%X]\n", 
                         RELOCATION_LOWER32( ulInfo ) );
                return FALSE;
                break;
            }

            //------------------------------------------------------------------
            // 계산 결과와 적용할 범위가 나왔으므로 해당 섹션에 적용
            //------------------------------------------------------------------
            switch( iNumberOfBytes )
            {
            case 8:
                *( ( Elf64_Sxword* ) 
                   ( pstSectionHeader[ iSectionIndexToRelocation ].sh_addr + 
                     ulOffset ) ) += lResult;
                break;

            case 4:
                *( ( int* ) 
                   ( pstSectionHeader[ iSectionIndexToRelocation ].sh_addr + 
                     ulOffset ) ) += ( int ) lResult;
                break;

            case 2:
                *( ( short* ) 
                   ( pstSectionHeader[ iSectionIndexToRelocation ].sh_addr + 
                     ulOffset ) ) += ( short ) lResult;
                break;
            
            case 1:
                *( ( char* ) 
                   ( pstSectionHeader[ iSectionIndexToRelocation ].sh_addr + 
                     ulOffset ) ) += ( char ) lResult;
                break;

                // 그 외의 크기는 지원하지 않으므로 오류를 표시하고 종료
            default:
                printf( "Relocation error. Relocation byte size is [%d]byte\n", 
                         iNumberOfBytes );
                return FALSE;
                break;
            }
        }
    }
    return TRUE;
}

/**
 *  태스크에 인자 문자열 저장
 *
 *  기능   : 새 태스크의 스택 맨 위에 문자열을 복사하고 RDI가 그것을 가리키게 한다. 프로그램의 첫 번째 인자가 된다
 *  입력   : pstTask (TCB*) - 인자를 받을 태스크
 *           pcArgumentString (const char*) - 인자 문자열 (1023바이트까지). NULL이면 빈 문자열
 *  출력   : pstTask (TCB*) - 인자를 받을 태스크
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → ExecuteProgram() → AddArgumentStringToTask()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → ExecuteProgram() → AddArgumentStringToTask()
 *  호출하는 곳 : ExecuteProgram()
 *  호출하는 함수 : strlen(), memcpy()
 */
static void AddArgumentStringToTask( TCB* pstTask, const char* pcArgumentString )
{
    int iLength;
    int iAlignedLength;
    QWORD qwNewRSPAddress;
    
    // 인자 문자열의 길이 계산
    if( pcArgumentString == NULL )
    {
        iLength = 0;
    }
    else
    {
        // 인자 문자열은 최대 1Kbyte까지 전달
        iLength = strlen( pcArgumentString );

        if( iLength > 1023 )
        {
            iLength = 1023;
        }
    }
    
    // 인자 문자열의 길이를 8바이트로 정렬
    // [비트] 7을 더하고 아래 3비트를 지워 8의 배수로 올린다
    iAlignedLength = ( iLength + 7 ) & 0xFFFFFFF8;
    
    // 새로운 RSP 레지스터의 값을 계산하고 스택에 인자 리스트를 복사
    qwNewRSPAddress = pstTask->stContext.vqRegister[ TASK_RSPOFFSET ] - 
        ( QWORD ) iAlignedLength;
    memcpy( ( void* ) qwNewRSPAddress, pcArgumentString, iLength );
    *( ( BYTE* ) qwNewRSPAddress + iLength ) = '\0';
    
    // RSP 레지스터와 RBP 레지스터의 값을 새로운 스택 어드레스로 갱신
    pstTask->stContext.vqRegister[ TASK_RSPOFFSET ] = qwNewRSPAddress;
    pstTask->stContext.vqRegister[ TASK_RBPOFFSET ] = qwNewRSPAddress;
    
    // 첫 번째 파라미터로 사용되는 RDI 레지스터를 파라미터가 저장된 스택의 어드레스로 지정
    pstTask->stContext.vqRegister[ TASK_RDIOFFSET ] = qwNewRSPAddress;
}

/**
 *  응용프로그램에서 동작하는 스레드를 생성
 *
 *  입력   : qwEntryPoint (QWORD) - 스레드 함수의 주소
 *           qwArgument (QWORD) - 스레드 함수에 넘길 값 (RDI)
 *           bAffinity (WORD) - 실행할 코어 번호
 *           qwExitFunction (QWORD) - 스레드 함수가 끝나면 돌아갈 주소
 *  반환   : QWORD - 스레드의 태스크 ID, 실패하면 TASK_INVALIDID
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → CreateThread()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → CreateThread()
 *  호출하는 곳 : ProcessSystemCall()
 *  호출하는 함수 : CreateTask()
 */
QWORD CreateThread( QWORD qwEntryPoint, QWORD qwArgument, WORD bAffinity, 
        QWORD qwExitFunction )
{
    TCB* pstTask;
    
    // 유저 레벨 응용프로그램 태스크 생성
    // [비트] 유저 레벨 + 스레드 플래그로 만든다
    pstTask = CreateTask( TASK_FLAGS_USERLEVEL | TASK_FLAGS_THREAD, NULL, 0, 
                           qwEntryPoint, bAffinity );
    if( pstTask == NULL )
    {
        return TASK_INVALIDID;
    }

    // 종료될 때 호출되는 EndTask() 함수를 전달받은 함수로 대체
    // 종료될 때 호출되는 함수는 현재 RSP 레지스터가 가리키고 있음
    *( ( QWORD* ) pstTask->stContext.vqRegister[ TASK_RSPOFFSET ] ) = 
        qwExitFunction;
    
    // 첫 번째 파라미터로 사용되는 RDI 레지스터에 인자를 삽입
    pstTask->stContext.vqRegister[ TASK_RDIOFFSET ] = qwArgument;
    
    return pstTask->stLink.qwID;
}

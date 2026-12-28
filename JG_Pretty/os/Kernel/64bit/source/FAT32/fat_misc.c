/**
 *  파일 : FAT32/fat_misc.c
 *
 *  전체 기능 : FAT 라이브러리: 긴 이름과 짧은 이름, 날짜 바꾸기
 *
 *  이 파일을 쓰는 곳 : FAT32/fat_access.c, FAT32/fat_filelib.c, FAT32/fat_write.c
 */
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
//                            FAT16/32 File IO Library
//                                    V2.6
//                              Ultra-Embedded.com
//                            Copyright 2003 - 2012
//
//                         Email: admin@ultra-embedded.com
//
//                                License: GPL
//   If you would like a version with a more permissive license for use in
//   closed source commercial applications please contact me for details.
//-----------------------------------------------------------------------------
//
// This file is part of FAT File IO Library.
//
// FAT File IO Library is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// FAT File IO Library is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with FAT File IO Library; if not, write to the Free Software
// Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA  02111-1307  USA
//-----------------------------------------------------------------------------
//-----------------------------------------------------------------------------
#include "fat_misc.h"

//-----------------------------------------------------------------------------
// fatfs_lfn_cache_init: Clear long file name cache
//-----------------------------------------------------------------------------
/**
 *  긴 이름 모으기 시작
 *
 *  입력   : lfn (struct lfn_cache*) - 모으는 중인 긴 이름
 *           wipeTable (int) - 1이면 버퍼도 지운다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _open_file() → fatfs_get_file_entry() → fatfs_lfn_cache_init()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _open_file() → fatfs_get_file_entry() → fatfs_lfn_cache_init()
 *  호출하는 곳 : fatfs_get_file_entry(), fatfs_list_directory_next()
 *  호출하는 함수 : memset()
 */
void fatfs_lfn_cache_init(struct lfn_cache *lfn, int wipeTable)
{
    int i = 0;

    lfn->no_of_strings = 0;

#if FATFS_INC_LFN_SUPPORT

    // Zero out buffer also
    if (wipeTable)
        for (i=0;i<MAX_LONGFILENAME_ENTRIES;i++)
            memset(lfn->String[i], 0x00, MAX_LFN_ENTRY_LENGTH);
#endif
}
//-----------------------------------------------------------------------------
// fatfs_lfn_cache_entry - Function extracts long file name text from sector
// at a specific offset
//-----------------------------------------------------------------------------
#if FATFS_INC_LFN_SUPPORT
/**
 *  긴 이름 칸 하나의 13글자를 모으기
 *
 *  입력   : lfn (struct lfn_cache*) - 모으는 중인 긴 이름
 *           entryBuffer (uint8*) - 32바이트 폴더 칸
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _open_file() → fatfs_get_file_entry() → fatfs_lfn_cache_entry()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _open_file() → fatfs_get_file_entry() → fatfs_lfn_cache_entry()
 *  호출하는 곳 : fatfs_get_file_entry(), fatfs_list_directory_next()
 */
void fatfs_lfn_cache_entry(struct lfn_cache *lfn, uint8 *entryBuffer)
{
    uint8 LFNIndex, i;
    // [비트] 아래 5비트가 몇 번째 조각인지 나타낸다
    LFNIndex = entryBuffer[0] & 0x1F;

    // Limit file name to cache size!
    if (LFNIndex > MAX_LONGFILENAME_ENTRIES)
        return ;

    // This is an error condition
    if (LFNIndex == 0)
        return ;

    if (lfn->no_of_strings == 0)
        lfn->no_of_strings = LFNIndex;

    lfn->String[LFNIndex-1][0] = entryBuffer[1];
    lfn->String[LFNIndex-1][1] = entryBuffer[3];
    lfn->String[LFNIndex-1][2] = entryBuffer[5];
    lfn->String[LFNIndex-1][3] = entryBuffer[7];
    lfn->String[LFNIndex-1][4] = entryBuffer[9];
    lfn->String[LFNIndex-1][5] = entryBuffer[0x0E];
    lfn->String[LFNIndex-1][6] = entryBuffer[0x10];
    lfn->String[LFNIndex-1][7] = entryBuffer[0x12];
    lfn->String[LFNIndex-1][8] = entryBuffer[0x14];
    lfn->String[LFNIndex-1][9] = entryBuffer[0x16];
    lfn->String[LFNIndex-1][10] = entryBuffer[0x18];
    lfn->String[LFNIndex-1][11] = entryBuffer[0x1C];
    lfn->String[LFNIndex-1][12] = entryBuffer[0x1E];

    for (i=0; i<MAX_LFN_ENTRY_LENGTH; i++)
        if (lfn->String[LFNIndex-1][i]==0xFF)
            lfn->String[LFNIndex-1][i] = 0x20; // Replace with spaces
}
#endif
//-----------------------------------------------------------------------------
// fatfs_lfn_cache_get: Get a reference to the long filename
//-----------------------------------------------------------------------------
#if FATFS_INC_LFN_SUPPORT
/**
 *  모은 긴 이름 얻기
 *
 *  입력   : lfn (struct lfn_cache*) - 모으는 중인 긴 이름
 *  반환   : char* - 이름 문자열
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _open_file() → fatfs_get_file_entry() → fatfs_lfn_cache_get()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _open_file() → fatfs_get_file_entry() → fatfs_lfn_cache_get()
 *  호출하는 곳 : fatfs_get_file_entry(), fatfs_list_directory_next()
 */
char* fatfs_lfn_cache_get(struct lfn_cache *lfn)
{
    // Null terminate long filename
    if (lfn->no_of_strings == MAX_LONGFILENAME_ENTRIES)
        lfn->Null = '\0';
    else if (lfn->no_of_strings)
        lfn->String[lfn->no_of_strings][0] = '\0';
    else
        lfn->String[0][0] = '\0';

    return (char*)&lfn->String[0][0];
}
#endif
//-----------------------------------------------------------------------------
// fatfs_entry_lfn_text: If LFN text entry found
//-----------------------------------------------------------------------------
#if FATFS_INC_LFN_SUPPORT
/**
 *  긴 이름 칸인가
 *
 *  입력   : entry (struct fat_dir_entry*) - 폴더 항목
 *  반환   : int - 맞으면 1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fclose() → fatfs_update_file_length() → fatfs_entry_lfn_text()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fclose() → fatfs_update_file_length() → fatfs_entry_lfn_text()
 *  호출하는 곳 : fatfs_get_file_entry(), fatfs_sfn_exists(), fatfs_update_file_length(), fatfs_mark_file_deleted(), fatfs_list_directory_next(), fatfs_find_free_dir_offset()
 */
int fatfs_entry_lfn_text(struct fat_dir_entry *entry)
{
    // [비트] 속성의 아래 4비트가 모두 1이면 긴 이름 칸이다
    if ((entry->Attr & FILE_ATTR_LFN_TEXT) == FILE_ATTR_LFN_TEXT)
        return 1;
    else
        return 0;
}
#endif
//-----------------------------------------------------------------------------
// fatfs_entry_lfn_invalid: If SFN found not relating to LFN
//-----------------------------------------------------------------------------
#if FATFS_INC_LFN_SUPPORT
/**
 *  긴 이름과 이어지지 않는 칸인가 (빈 칸, 지운 칸, 볼륨 이름)
 *
 *  입력   : entry (struct fat_dir_entry*) - 폴더 항목
 *  반환   : int - 맞으면 1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fclose() → fatfs_update_file_length() → fatfs_entry_lfn_invalid()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fclose() → fatfs_update_file_length() → fatfs_entry_lfn_invalid()
 *  호출하는 곳 : fatfs_get_file_entry(), fatfs_sfn_exists(), fatfs_update_file_length(), fatfs_mark_file_deleted(), fatfs_list_directory_next()
 */
int fatfs_entry_lfn_invalid(struct fat_dir_entry *entry)
{
    if ( (entry->Name[0]==FILE_HEADER_BLANK)  ||
         (entry->Name[0]==FILE_HEADER_DELETED)||
         (entry->Attr==FILE_ATTR_VOLUME_ID) ||
         // [비트] 시스템 파일이나 숨긴 파일
         (entry->Attr & FILE_ATTR_SYSHID) )
        return 1;
    else
        return 0;
}
#endif
//-----------------------------------------------------------------------------
// fatfs_entry_lfn_exists: If LFN exists and correlation SFN found
//-----------------------------------------------------------------------------
#if FATFS_INC_LFN_SUPPORT
/**
 *  모은 긴 이름에 딸린 짧은 이름 칸인가
 *
 *  입력   : lfn (struct lfn_cache*) - 모으는 중인 긴 이름
 *           entry (struct fat_dir_entry*) - 폴더 항목
 *  반환   : int - 맞으면 1
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _open_file() → fatfs_get_file_entry() → fatfs_entry_lfn_exists()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _open_file() → fatfs_get_file_entry() → fatfs_entry_lfn_exists()
 *  호출하는 곳 : fatfs_get_file_entry(), fatfs_list_directory_next()
 */
int fatfs_entry_lfn_exists(struct lfn_cache *lfn, struct fat_dir_entry *entry)
{
    if ( (entry->Attr!=FILE_ATTR_LFN_TEXT) &&
         (entry->Name[0]!=FILE_HEADER_BLANK) &&
         (entry->Name[0]!=FILE_HEADER_DELETED) &&
         (entry->Attr!=FILE_ATTR_VOLUME_ID) &&
         // [비트] 시스템 파일이나 숨긴 파일이 아니어야 한다
         (!(entry->Attr&FILE_ATTR_SYSHID)) &&
         (lfn->no_of_strings) )
        return 1;
    else
        return 0;
}
#endif
//-----------------------------------------------------------------------------
// fatfs_entry_sfn_only: If SFN only exists
//-----------------------------------------------------------------------------
/**
 *  짧은 이름만 있는 칸인가
 *
 *  입력   : entry (struct fat_dir_entry*) - 폴더 항목
 *  반환   : int - 맞으면 1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fclose() → fatfs_update_file_length() → fatfs_entry_sfn_only()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fclose() → fatfs_update_file_length() → fatfs_entry_sfn_only()
 *  호출하는 곳 : fatfs_get_file_entry(), fatfs_sfn_exists(), fatfs_update_file_length(), fatfs_mark_file_deleted(), fatfs_list_directory_next()
 */
int fatfs_entry_sfn_only(struct fat_dir_entry *entry)
{
    if ( (entry->Attr!=FILE_ATTR_LFN_TEXT) &&
         (entry->Name[0]!=FILE_HEADER_BLANK) &&
         (entry->Name[0]!=FILE_HEADER_DELETED) &&
         (entry->Attr!=FILE_ATTR_VOLUME_ID) &&
         // [비트] 시스템 파일이나 숨긴 파일이 아니어야 한다
         (!(entry->Attr&FILE_ATTR_SYSHID)) )
        return 1;
    else
        return 0;
}
// TODO: FILE_ATTR_SYSHID ?!?!??!
//-----------------------------------------------------------------------------
// fatfs_entry_is_dir: Returns 1 if a directory
//-----------------------------------------------------------------------------
/**
 *  폴더인가
 *
 *  입력   : entry (struct fat_dir_entry*) - 폴더 항목
 *  반환   : int - 맞으면 1
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _open_file() → _open_directory() → fatfs_entry_is_dir()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _open_file() → _open_directory() → fatfs_entry_is_dir()
 *  호출하는 곳 : fatfs_list_directory_next(), _open_directory()
 */
int fatfs_entry_is_dir(struct fat_dir_entry *entry)
{
    // [비트] 폴더 표시 비트
    if (entry->Attr & FILE_TYPE_DIR)
        return 1;
    else
        return 0;
}
//-----------------------------------------------------------------------------
// fatfs_entry_is_file: Returns 1 is a file entry
//-----------------------------------------------------------------------------
/**
 *  파일인가
 *
 *  입력   : entry (struct fat_dir_entry*) - 폴더 항목
 *  반환   : int - 맞으면 1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fopen() → _open_file() → fatfs_entry_is_file()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _open_file() → fatfs_entry_is_file()
 *  호출하는 곳 : _open_file()
 */
int fatfs_entry_is_file(struct fat_dir_entry *entry)
{
    // [비트] 보통 파일(보관) 표시 비트
    if (entry->Attr & FILE_TYPE_FILE)
        return 1;
    else
        return 0;
}
//-----------------------------------------------------------------------------
// fatfs_lfn_entries_required: Calculate number of 13 characters entries
//-----------------------------------------------------------------------------
#if FATFS_INC_LFN_SUPPORT
/**
 *  긴 이름에 필요한 칸 수 (한 칸에 13글자)
 *
 *  입력   : filename (char*) - 파일 이름
 *  반환   : int - 칸 수
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _create_file() → fatfs_add_file_entry() → fatfs_lfn_entries_required()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _create_file() → fatfs_add_file_entry() → fatfs_lfn_entries_required()
 *  호출하는 곳 : fatfs_filename_to_lfn(), fatfs_add_file_entry()
 *  호출하는 함수 : strlen()
 */
int fatfs_lfn_entries_required(char *filename)
{
    int length = (int)strlen(filename);

    if (length)
        return (length + MAX_LFN_ENTRY_LENGTH - 1) / MAX_LFN_ENTRY_LENGTH;
    else
        return 0;
}
#endif
//-----------------------------------------------------------------------------
// fatfs_filename_to_lfn:
//-----------------------------------------------------------------------------
#if FATFS_INC_LFN_SUPPORT
/**
 *  이름의 한 조각을 긴 이름 칸으로 만들기
 *
 *  입력   : filename (char*) - 파일 이름
 *           entry (int) - 조각 번호 (0부터)
 *           sfnChk (uint8) - 짧은 이름의 검사합
 *  출력   : buffer (uint8*) - 32바이트 폴더 칸
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _create_file() → fatfs_add_file_entry() → fatfs_filename_to_lfn()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _create_file() → fatfs_add_file_entry() → fatfs_filename_to_lfn()
 *  호출하는 곳 : fatfs_add_file_entry()
 *  호출하는 함수 : strlen(), fatfs_lfn_entries_required(), memset()
 */
void fatfs_filename_to_lfn(char *filename, uint8 *buffer, int entry, uint8 sfnChk)
{
    int i;
    int nameIndexes[MAX_LFN_ENTRY_LENGTH] = {1,3,5,7,9,0x0E,0x10,0x12,0x14,0x16,0x18,0x1C,0x1E};

    // 13 characters entries
    int length = (int)strlen(filename);
    int entriesRequired = fatfs_lfn_entries_required(filename);

    // Filename offset
    int start = entry * MAX_LFN_ENTRY_LENGTH;

    // Initialise to zeros
    memset(buffer, 0x00, FAT_DIR_ENTRY_SIZE);

    // LFN entry number
    // [비트] 마지막 조각이면 비트 6을 켠다
    buffer[0] = (uint8)(((entriesRequired-1)==entry)?(0x40|(entry+1)):(entry+1));

    // LFN flag
    buffer[11] = 0x0F;

    // Checksum of short filename
    buffer[13] = sfnChk;

    // Copy to buffer
    for (i=0;i<MAX_LFN_ENTRY_LENGTH;i++)
    {
        if ( (start+i) < length )
            buffer[nameIndexes[i]] = filename[start+i];
        else if ( (start+i) == length )
            buffer[nameIndexes[i]] = 0x00;
        else
        {
            buffer[nameIndexes[i]] = 0xFF;
            buffer[nameIndexes[i]+1] = 0xFF;
        }
    }
}
#endif
//-----------------------------------------------------------------------------
// fatfs_sfn_create_entry: Create the short filename directory entry
//-----------------------------------------------------------------------------
#if FATFS_INC_WRITE_SUPPORT
/**
 *  짧은 이름 칸 만들기
 *
 *  입력   : shortfilename (char*) - 짧은 이름 (11글자)
 *           size (uint32) - 파일 크기
 *           startCluster (uint32) - 데이터의 첫 클러스터
 *           dir (int) - 1이면 폴더
 *  출력   : entry (struct fat_dir_entry*) - 폴더 항목
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _create_file() → fatfs_add_file_entry() → fatfs_sfn_create_entry()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _create_file() → fatfs_add_file_entry() → fatfs_sfn_create_entry()
 *  호출하는 곳 : fatfs_add_file_entry()
 */
void fatfs_sfn_create_entry(char *shortfilename, uint32 size, uint32 startCluster, struct fat_dir_entry *entry, int dir)
{
    int i;

    // Copy short filename
    for (i=0;i<FAT_SFN_SIZE_FULL;i++)
        entry->Name[i] = shortfilename[i];

    // Unless we have a RTC we might as well set these to 1980
    entry->CrtTimeTenth = 0x00;
    entry->CrtTime[1] = entry->CrtTime[0] = 0x00;
    entry->CrtDate[1] = 0x00;
    entry->CrtDate[0] = 0x20;
    entry->LstAccDate[1] = 0x00;
    entry->LstAccDate[0] = 0x20;
    entry->WrtTime[1] = entry->WrtTime[0] = 0x00;
    entry->WrtDate[1] = 0x00;
    entry->WrtDate[0] = 0x20;

    if (!dir)
        entry->Attr = FILE_TYPE_FILE;
    else
        entry->Attr = FILE_TYPE_DIR;

    entry->NTRes = 0x00;

    // [비트] 첫 클러스터 번호의 위 16비트
    entry->FstClusHI = FAT_HTONS((uint16)((startCluster>>16) & 0xFFFF));
    // [비트] 첫 클러스터 번호의 아래 16비트
    entry->FstClusLO = FAT_HTONS((uint16)((startCluster>>0) & 0xFFFF));
    entry->FileSize = FAT_HTONL(size);
}
#endif
//-----------------------------------------------------------------------------
// fatfs_lfn_create_sfn: Create a padded SFN
//-----------------------------------------------------------------------------
#if FATFS_INC_WRITE_SUPPORT
/**
 *  긴 이름에서 짧은 이름 만들기
 *
 *  입력   : filename (char*) - 파일 이름
 *  출력   : sfn_output (char*) - 짧은 이름 (11글자)
 *  반환   : int - 성공하면 1, "."으로 시작하면 0
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fopen() → _create_file() → fatfs_lfn_create_sfn()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _create_file() → fatfs_lfn_create_sfn()
 *  호출하는 곳 : _create_directory(), _create_file()
 *  호출하는 함수 : strlen(), memset()
 */
int fatfs_lfn_create_sfn(char *sfn_output, char *filename)
{
    int i;
    int dotPos = -1;
    char ext[3];
    int pos;
    int len = (int)strlen(filename);

    // Invalid to start with .
    if (filename[0]=='.')
        return 0;

    memset(sfn_output, ' ', FAT_SFN_SIZE_FULL);
    memset(ext, ' ', 3);

    // Find dot seperator
    for (i = 0; i< len; i++)
    {
        if (filename[i]=='.')
            dotPos = i;
    }

    // Extract extensions
    if (dotPos!=-1)
    {
        // Copy first three chars of extension
        for (i = (dotPos+1); i < (dotPos+1+3); i++)
            if (i<len)
                ext[i-(dotPos+1)] = filename[i];

        // Shorten the length to the dot position
        len = dotPos;
    }

    // Add filename part
    pos = 0;
    for (i=0;i<len;i++)
    {
        if ( (filename[i]!=' ') && (filename[i]!='.') )
        {
            if (filename[i] >= 'a' && filename[i] <= 'z')
                sfn_output[pos++] = filename[i] - 'a' + 'A';
            else
                sfn_output[pos++] = filename[i];
        }

        // Fill upto 8 characters
        if (pos==FAT_SFN_SIZE_PARTIAL)
            break;
    }

    // Add extension part
    for (i=FAT_SFN_SIZE_PARTIAL;i<FAT_SFN_SIZE_FULL;i++)
    {
        if (ext[i-FAT_SFN_SIZE_PARTIAL] >= 'a' && ext[i-FAT_SFN_SIZE_PARTIAL] <= 'z')
            sfn_output[i] = ext[i-FAT_SFN_SIZE_PARTIAL] - 'a' + 'A';
        else
            sfn_output[i] = ext[i-FAT_SFN_SIZE_PARTIAL];
    }

    return 1;
}
//-----------------------------------------------------------------------------
// fatfs_itoa:
//-----------------------------------------------------------------------------
/**
 *  숫자를 10진 문자열로
 *
 *  입력   : num (uint32) - 숫자
 *  출력   : s (char*) - 문자열
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fopen() → _create_file() → fatfs_lfn_generate_tail() → fatfs_itoa()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _create_file() → fatfs_lfn_generate_tail() → fatfs_itoa()
 *  호출하는 곳 : fatfs_lfn_generate_tail()
 */
static void fatfs_itoa(uint32 num, char *s)
{
    char* cp;
    char outbuf[12];
    const char digits[] = "0123456789ABCDEF";

    // Build string backwards
    cp = outbuf;
    do
    {
        *cp++ = digits[(int)(num % 10)];
    }
    while ((num /= 10) > 0);

    *cp-- = 0;

    // Copy in forwards
    while (cp >= outbuf)
        *s++ = *cp--;

    *s = 0;
}
#endif
//-----------------------------------------------------------------------------
// fatfs_lfn_generate_tail:
// sfn_input = Input short filename, spaced format & in upper case
// sfn_output = Output short filename with tail
//-----------------------------------------------------------------------------
#if FATFS_INC_LFN_SUPPORT
#if FATFS_INC_WRITE_SUPPORT
/**
 *  짧은 이름 뒤에 "~번호" 붙이기
 *
 *  입력   : sfn_input (char*) - 짧은 이름
 *           tailNum (uint32) - 번호 (99999까지)
 *  출력   : sfn_output (char*) - 번호를 붙인 이름
 *  반환   : int - 성공하면 1
 *  콜스택 : 부트로더 → START → Main() → StartWindowManager() → InitializeGUISystem() → DrawBackgroundImage() → fl_fopen() → _create_file() → fatfs_lfn_generate_tail()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fopen() → _create_file() → fatfs_lfn_generate_tail()
 *  호출하는 곳 : _create_directory(), _create_file()
 *  호출하는 함수 : memset(), fatfs_itoa(), memcpy(), strlen()
 */
int fatfs_lfn_generate_tail(char *sfn_output, char *sfn_input, uint32 tailNum)
{
    int tail_chars;
    char tail_str[12];

    if (tailNum > 99999)
        return 0;

    // Convert to number
    memset(tail_str, 0x00, sizeof(tail_str));
    tail_str[0] = '~';
    fatfs_itoa(tailNum, tail_str+1);

    // Copy in base filename
    memcpy(sfn_output, sfn_input, FAT_SFN_SIZE_FULL);

    // Overwrite with tail
    tail_chars = (int)strlen(tail_str);
    memcpy(sfn_output+(FAT_SFN_SIZE_PARTIAL-tail_chars), tail_str, tail_chars);

    return 1;
}
#endif
#endif
//-----------------------------------------------------------------------------
// fatfs_convert_from_fat_time: Convert FAT time to h/m/s
//-----------------------------------------------------------------------------
#if FATFS_INC_TIME_DATE_SUPPORT
/**
 *  FAT의 시각을 시, 분, 초로 나누기
 *
 *  입력   : fat_time (uint16) - FAT의 시각
 *  출력   : hours (int*) - 시
 *           minutes (int*) - 분
 *           seconds (int*) - 초
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_listdirectory() → fatfs_convert_from_fat_time()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → fl_listdirectory() → fatfs_convert_from_fat_time()
 *  호출하는 곳 : fl_listdirectory()
 */
void fatfs_convert_from_fat_time(uint16 fat_time, int *hours, int *minutes, int *seconds)
{
    // [비트] 비트 15~11
    *hours = (fat_time >> FAT_TIME_HOURS_SHIFT) & FAT_TIME_HOURS_MASK;
    // [비트] 비트 10~5
    *minutes = (fat_time >> FAT_TIME_MINUTES_SHIFT) & FAT_TIME_MINUTES_MASK;
    // [비트] 비트 4~0 (2초 단위)
    *seconds = (fat_time >> FAT_TIME_SECONDS_SHIFT) & FAT_TIME_SECONDS_MASK;
    *seconds = *seconds * FAT_TIME_SECONDS_SCALE;
}
//-----------------------------------------------------------------------------
// fatfs_convert_from_fat_date: Convert FAT date to d/m/y
//-----------------------------------------------------------------------------
/**
 *  FAT의 날짜를 연, 월, 일로 나누기
 *
 *  입력   : fat_date (uint16) - FAT의 날짜
 *  출력   : day (int*) - 일
 *           month (int*) - 월
 *           year (int*) - 연도
 *  반환   : 없음
 *  콜스택 : 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_listdirectory() → fatfs_convert_from_fat_date()
 *           또는 부트로더 → START → Main() → InitializeSystemCall() → (콜백) SystemCallEntryPoint → ProcessSystemCall() → fl_listdirectory() → fatfs_convert_from_fat_date()
 *  호출하는 곳 : fl_listdirectory()
 */
void fatfs_convert_from_fat_date(uint16 fat_date, int *day, int *month, int *year)
{
    // [비트] 비트 4~0
    *day = (fat_date >> FAT_DATE_DAY_SHIFT) & FAT_DATE_DAY_MASK;
    // [비트] 비트 8~5
    *month = (fat_date >> FAT_DATE_MONTH_SHIFT) & FAT_DATE_MONTH_MASK;
    // [비트] 비트 15~9 (1980년부터)
    *year = (fat_date >> FAT_DATE_YEAR_SHIFT) & FAT_DATE_YEAR_MASK;
    *year = *year + FAT_DATE_YEAR_OFFSET;
}
//-----------------------------------------------------------------------------
// fatfs_convert_to_fat_time: Convert h/m/s to FAT time
//-----------------------------------------------------------------------------
/**
 *  시, 분, 초를 FAT의 시각으로
 *
 *  입력   : hours (int) - 시
 *           minutes (int) - 분
 *           seconds (int) - 초
 *  반환   : uint16 - FAT의 시각
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fclose() → fatfs_update_file_length() → fatfs_update_timestamps() → fatfs_convert_to_fat_time()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fclose() → fatfs_update_file_length() → fatfs_update_timestamps() → fatfs_convert_to_fat_time()
 *  호출하는 곳 : fatfs_update_timestamps()
 */
uint16 fatfs_convert_to_fat_time(int hours, int minutes, int seconds)
{
    uint16 fat_time = 0;

    // Most FAT times are to a resolution of 2 seconds
    seconds /= FAT_TIME_SECONDS_SCALE;

    // [비트] 비트 15~11
    fat_time = (hours & FAT_TIME_HOURS_MASK) << FAT_TIME_HOURS_SHIFT;
    // [비트] 비트 10~5
    fat_time|= (minutes & FAT_TIME_MINUTES_MASK) << FAT_TIME_MINUTES_SHIFT;
    // [비트] 비트 4~0 (2초 단위)
    fat_time|= (seconds & FAT_TIME_SECONDS_MASK) << FAT_TIME_SECONDS_SHIFT;

    return fat_time;
}
//-----------------------------------------------------------------------------
// fatfs_convert_to_fat_date: Convert d/m/y to FAT date
//-----------------------------------------------------------------------------
/**
 *  연, 월, 일을 FAT의 날짜로
 *
 *  입력   : day (int) - 일
 *           month (int) - 월
 *           year (int) - 연도
 *  반환   : uint16 - FAT의 날짜
 *  콜스택 : 부트로더 → START → Main() → … → DrawBackgroundImage() → fl_fclose() → fatfs_update_file_length() → fatfs_update_timestamps() → fatfs_convert_to_fat_date()
 *           또는 사용자 프로그램(syscall) → SystemCallEntryPoint → ProcessSystemCall() → fl_fclose() → fatfs_update_file_length() → fatfs_update_timestamps() → fatfs_convert_to_fat_date()
 *  호출하는 곳 : fatfs_update_timestamps()
 */
uint16 fatfs_convert_to_fat_date(int day, int month, int year)
{
    uint16 fat_date = 0;

    // FAT dates are relative to 1980
    if (year >= FAT_DATE_YEAR_OFFSET)
        year -= FAT_DATE_YEAR_OFFSET;

    // [비트] 비트 4~0
    fat_date = (day & FAT_DATE_DAY_MASK) << FAT_DATE_DAY_SHIFT;
    // [비트] 비트 8~5
    fat_date|= (month & FAT_DATE_MONTH_MASK) << FAT_DATE_MONTH_SHIFT;
    // [비트] 비트 15~9 (1980년부터)
    fat_date|= (year & FAT_DATE_YEAR_MASK) << FAT_DATE_YEAR_SHIFT;

    return fat_date;
}
#endif
//-----------------------------------------------------------------------------
// fatfs_print_sector:
//-----------------------------------------------------------------------------
#ifdef FATFS_DEBUG
/**
 *  섹터 내용을 16진수로 출력 (디버그용)
 *
 *  입력   : sector (uint32) - 섹터 번호
 *           data (uint8*) - 섹터 내용
 *  반환   : 없음
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 */
void fatfs_print_sector(uint32 sector, uint8 *data)
{
    int i;
    int j;

    FAT_PRINTF(("Sector %d:\n", sector));

    for (i=0;i<FAT_SECTOR_SIZE;i++)
    {
        if (!((i) % 16))
        {
            FAT_PRINTF(("  %04d: ", i));
        }

        FAT_PRINTF(("%02x", data[i]));
        if (!((i+1) % 4))
        {
            FAT_PRINTF((" "));
        }

        if (!((i+1) % 16))
        {
            FAT_PRINTF(("   "));
            for (j=0;j<16;j++)
            {
                char ch = data[i-15+j];

                // Is printable?
                if (ch > 31 && ch < 127)
                {
                    FAT_PRINTF(("%c", ch));
                }
                else
                {
                    FAT_PRINTF(("."));
                }
            }

            FAT_PRINTF(("\n"));
        }
    }
}
#endif

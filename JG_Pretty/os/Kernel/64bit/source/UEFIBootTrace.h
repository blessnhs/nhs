/**
 *  파일 : UEFIBootTrace.h
 *
 *  전체 기능 : 부팅 중에 화면 왼쪽 위에 번호를 직접 그려 어디까지 왔는지 보여 주는 함수
 *    콘솔도 인터럽트도 없는 순간에 멈추면 마지막 번호로 어느 단계인지 알 수 있다
 *    부트로더(BootMain.c)와 커널(Main.c)이 같이 쓰므로 다른 함수를 부르지 않고 프레임버퍼에만 쓴다
 *      번호 1~5 : 부트로더, 6 이상 : 커널
 *
 *  이 파일을 쓰는 곳 : Main.c, WindowManagerTask.c, PCI.c
 */
#ifndef JGOS_UEFI_BOOT_TRACE_H
#define JGOS_UEFI_BOOT_TRACE_H

#include "UEFIBootInfo.h"

/**
 *  16진수 한 글자를 화면에 그리기
 *
 *  기능   : 가로 20, 세로 28화소의 검은 칸 안에 3x5 점 글꼴을 4배로 키워 그린다
 *           32비트 화면이 아니거나 칸이 화면 밖으로 나가면 그리지 않는다
 *  입력   : x (unsigned) - 칸의 왼쪽 위치 (화소)
 *           y (unsigned) - 칸의 위쪽 위치 (화소)
 *           digit (unsigned) - 그릴 숫자 (0~15)
 *           foreground (UEFI_U32) - 글자색 (0x00RRGGBB)
 *  출력   : info (const UEFIBOOTINFO*) - 가리키는 프레임버퍼에 화소를 쓴다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → UEFIBootTraceDigit()
 *  호출하는 곳 : UEFIBootTraceMark(), UEFIBootTraceError(), Main(), pci_trace_device(), StartWindowManager()
 */
static inline void UEFIBootTraceDigit(const UEFIBOOTINFO* info, unsigned x,
                                      unsigned y, unsigned digit, UEFI_U32 foreground)
{
    static const unsigned short glyphs[16] = {0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF, 0x7BED, 0x6BAE, 0x7927, 0x6B6E, 0x79E7, 0x79E4};
    if (!info || !info->qwFramebufferBase || info->dwBitsPerPixel != 32 ||
        digit > 15 || x + 20 > info->dwHorizontalResolution ||
        y + 28 > info->dwVerticalResolution ||
        info->dwPixelsPerScanLine < info->dwHorizontalResolution ||
        ((UEFI_U64)(y + 27) * info->dwPixelsPerScanLine + x + 20) * 4 > info->qwFramebufferSize)
        return;

    volatile UEFI_U32* fb = (volatile UEFI_U32*)info->qwFramebufferBase;
    for (unsigned row = 0; row < 28; row++)
        for (unsigned col = 0; col < 20; col++)
        {
            unsigned on = 0;
            if (row >= 4 && row < 24 && col >= 4 && col < 16)
                // [비트] 글꼴 한 글자는 15비트다 (위 줄의 왼쪽 점이 비트 14). 줄마다 3비트, 칸마다 1비트씩 오른쪽으로 밀어
                //        그 점의 비트를 맨 아래로 가져오고 & 1로 켜졌는지 본다
                on = (glyphs[digit] >> (14 - ((row - 4) / 4) * 3 - (col - 4) / 4)) & 1U;
            fb[(UEFI_U64)(y + row) * info->dwPixelsPerScanLine + x + col] = on ? foreground : 0;
        }
}

/**
 *  부팅 단계 번호 그리기
 *
 *  기능   : 단계마다 22화소씩 오른쪽에 그리므로 지나온 번호가 모두 남는다
 *  입력   : info (const UEFIBOOTINFO*) - 부팅 정보 (프레임버퍼 주소, 해상도). NULL이면 아무것도 하지 않는다
 *           step (unsigned) - 단계 번호. 숫자이면서 그리는 위치도 된다
 *  반환   : 없음
 *  콜스택 : 부트로더 → START → Main() → UEFIBootTraceMark()
 *  호출하는 곳 : Main(), StartWindowManager()
 *  호출하는 함수 : UEFIBootTraceDigit()
 */
static inline void UEFIBootTraceMark(const UEFIBOOTINFO* info, unsigned step)
{
    UEFIBootTraceDigit(info, 16 + 22 * step, 16, step, 0x00FFFFFFU);
}

/**
 *  오류 코드 그리기
 *
 *  기능   : 둘째 줄에 E와 16자리 16진수 상태 코드를 그린다. 부트로더가 ExitBootServices()에 실패했을 때 쓴다
 *  입력   : info (const UEFIBOOTINFO*) - 부팅 정보 (프레임버퍼 주소, 해상도). NULL이면 아무것도 하지 않는다
 *           status (UEFI_U64) - UEFI 상태 코드
 *  반환   : 없음
 *  주의   : 커널에서는 쓰지 않고 BootUEFI/BootMain.c의 efi_main()이 부른다
 *  콜스택 : 지금은 커널 안에서 호출하는 곳이 없다
 *  호출하는 함수 : UEFIBootTraceDigit()
 */
static inline void UEFIBootTraceError(const UEFIBOOTINFO* info, UEFI_U64 status)
{
    UEFIBootTraceDigit(info, 16, 48, 0xE, 0x00FFFFFFU);
    for (unsigned i = 0; i < 16; i++)
        UEFIBootTraceDigit(info, 38 + 22 * i, 48,
                           // [비트] 가장 높은 4비트부터 차례로 맨 아래로 밀고 & 15로 한 자리만 남긴다
                           (unsigned)((status >> (60 - 4 * i)) & 15U), 0x00FFFFFFU);
}
#endif

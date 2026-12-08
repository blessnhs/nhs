#ifndef JGOS_UEFI_BOOT_TRACE_H
#define JGOS_UEFI_BOOT_TRACE_H

#include "UEFIBootInfo.h"

// Draw hexadecimal checkpoints directly into the UEFI framebuffer.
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
                on = (glyphs[digit] >> (14 - ((row - 4) / 4) * 3 - (col - 4) / 4)) & 1U;
            fb[(UEFI_U64)(y + row) * info->dwPixelsPerScanLine + x + col] = on ? foreground : 0;
        }
}

static inline void UEFIBootTraceMark(const UEFIBOOTINFO* info, unsigned step)
{
    UEFIBootTraceDigit(info, 16 + 22 * step, 16, step, 0x00FFFFFFU);
}

static inline void UEFIBootTraceError(const UEFIBOOTINFO* info, UEFI_U64 status)
{
    UEFIBootTraceDigit(info, 16, 48, 0xE, 0x00FFFFFFU);
    for (unsigned i = 0; i < 16; i++)
        UEFIBootTraceDigit(info, 38 + 22 * i, 48,
                           (unsigned)((status >> (60 - 4 * i)) & 15U), 0x00FFFFFFU);
}
#endif

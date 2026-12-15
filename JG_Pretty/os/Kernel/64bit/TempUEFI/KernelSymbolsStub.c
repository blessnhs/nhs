#include "../source/Types.h"
typedef struct { DWORD dwAddr; DWORD dwNameOffset; } KERNEL_SYM_ENTRY;
const DWORD g_dwKernelSymbolCount = 0U;
const KERNEL_SYM_ENTRY g_vstKernelSymbols[] = { { 0U, 0U } };
const char g_vcKernelSymbolNames[] = "\0";

/*
 * igdkmd64.c - Intel(R) HD Graphics 530 (Skylake Gen9 GT2) Native PE32+ Kernel Driver (.sys)
 *
 * Built as a real 64-bit Windows Native Kernel Driver binary (Subsystem = NATIVE, AMD64):
 *   clang -target x86_64-unknown-windows -ffreestanding -O1 -c igdkmd64.c
 *   lld-link /subsystem:native /driver /nodefaultlib /entry:DriverEntry /out:igdkmd64.sys igdkmd64.obj
 *
 * Paired with igdlh64.inf for JG OS Device Manager (WinApps/devmgr.exe) hardware binding.
 */

typedef unsigned short WORD;
typedef unsigned int   DWORD;
typedef unsigned long long QWORD;
typedef long           NTSTATUS;

#define STATUS_SUCCESS 0L

/* Intel Skylake Gen9 (HD Graphics 530) Display / MMIO Register Offsets (BAR0 GTTMMADR) */
typedef struct {
    const char* name;
    WORD        vendorId;
    WORD        deviceId;
    DWORD       gen;
    DWORD       euCount;
    DWORD       pipeAConfReg;
    DWORD       planeACtlReg;
    DWORD       planeASurfReg;
    DWORD       planeAStrideReg;
} INTEL_GEN9_DESC;

static const INTEL_GEN9_DESC g_sklDevices[] = {
    { "Intel(R) HD Graphics 530 (Skylake DT GT2)",   0x8086, 0x1912, 9, 24, 0x70008U, 0x70180U, 0x7019CU, 0x70188U },
    { "Intel(R) HD Graphics 530 (Skylake Halo GT2)", 0x8086, 0x191B, 9, 24, 0x70008U, 0x70180U, 0x7019CU, 0x70188U },
    { "Intel(R) HD Graphics P530 (Skylake WKS GT2)", 0x8086, 0x191D, 9, 24, 0x70008U, 0x70180U, 0x7019CU, 0x70188U },
    { "Intel(R) HD Graphics 520 (Skylake ULT GT2)",  0x8086, 0x1916, 9, 24, 0x70008U, 0x70180U, 0x7019CU, 0x70188U },
    { "Intel(R) HD Graphics 515 (Skylake ULX GT2)",  0x8086, 0x191E, 9, 24, 0x70008U, 0x70180U, 0x7019CU, 0x70188U },
    { "Intel(R) HD Graphics 510 (Skylake DT GT1)",   0x8086, 0x1902, 9, 12, 0x70008U, 0x70180U, 0x7019CU, 0x70188U },
    { "Intel(R) Iris Graphics 540 (Skylake GT3e)",   0x8086, 0x1926, 9, 48, 0x70008U, 0x70180U, 0x7019CU, 0x70188U },
    { "Intel(R) Iris Pro 580 (Skylake GT4e)",        0x8086, 0x193B, 9, 72, 0x70008U, 0x70180U, 0x7019CU, 0x70188U }
};

__declspec(dllexport) const INTEL_GEN9_DESC* IgfxQueryDeviceTable(DWORD* outCount)
{
    if (outCount) *outCount = (DWORD)(sizeof(g_sklDevices) / sizeof(g_sklDevices[0]));
    return g_sklDevices;
}

__declspec(dllexport) NTSTATUS DriverEntry(void* driverObject, void* registryPath)
{
    (void)driverObject;
    (void)registryPath;
    return STATUS_SUCCESS;
}

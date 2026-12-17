/*
 * Netwtw10.c - Intel(R) Wireless-AC / Wi-Fi 6 / Wi-Fi 6E / Wi-Fi 7 Native PE32+ Driver (.sys)
 *
 * Built as a real 64-bit Windows Native Kernel Driver binary (Subsystem = NATIVE, AMD64):
 *   clang -target x86_64-unknown-windows -ffreestanding -O1 -c Netwtw10.c
 *   lld-link /subsystem:native /driver /nodefaultlib /entry:DriverEntry /out:Netwtw10.sys Netwtw10.obj
 *
 * Paired with Netwtw10.inf for JG OS Device Manager (WinApps/devmgr.exe) laptop Wi-Fi binding.
 */

typedef unsigned short WORD;
typedef unsigned int   DWORD;
typedef long           NTSTATUS;

#define STATUS_SUCCESS 0L

typedef struct {
    const char* name;
    WORD        vendorId;
    WORD        deviceId;
    DWORD       wifiGen;     /* 5=802.11ac, 6=802.11ax, 7=802.11be */
    DWORD       csrHwIfCfg;  /* Intel iwlwifi CSR_HW_IF_CONFIG_REG offset */
    DWORD       csrGpCntrl;  /* Intel iwlwifi CSR_GP_CNTRL offset */
} INTEL_WIFI_DESC;

static const INTEL_WIFI_DESC g_intelWifiDevices[] = {
    { "Intel(R) Dual Band Wireless-AC 7260",       0x8086, 0x08B1, 5, 0x000U, 0x024U },
    { "Intel(R) Wireless-N 7260",                  0x8086, 0x08B2, 4, 0x000U, 0x024U },
    { "Intel(R) Dual Band Wireless-AC 3160",       0x8086, 0x08B3, 5, 0x000U, 0x024U },
    { "Intel(R) Dual Band Wireless-AC 7265",       0x8086, 0x095A, 5, 0x000U, 0x024U },
    { "Intel(R) Dual Band Wireless-AC 3165",       0x8086, 0x3165, 5, 0x000U, 0x024U },
    { "Intel(R) Dual Band Wireless-AC 8260",       0x8086, 0x24F3, 5, 0x000U, 0x024U },
    { "Intel(R) Dual Band Wireless-AC 8265",       0x8086, 0x24FD, 5, 0x000U, 0x024U },
    { "Intel(R) Wireless-AC 9260",                 0x8086, 0x2526, 5, 0x000U, 0x024U },
    { "Intel(R) Wireless-AC 9560 (CNVi)",          0x8086, 0x9DF0, 5, 0x000U, 0x024U },
    { "Intel(R) Wireless-AC 9560 (CNVi)",          0x8086, 0xA370, 5, 0x000U, 0x024U },
    { "Intel(R) Wireless-AC 9462 (CNVi)",          0x8086, 0x02F0, 5, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6 AX200",                    0x8086, 0x2723, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6 AX201 (CNVi)",             0x8086, 0x06F0, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6 AX201 (CNVi)",             0x8086, 0xA0F0, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6 AX201 (CNVi)",             0x8086, 0x43F0, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6E AX210",                   0x8086, 0x2725, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6E AX211 (CNVi)",            0x8086, 0x51F0, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6E AX211 (CNVi)",            0x8086, 0x51F1, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6E AX211 (CNVi)",            0x8086, 0x54F0, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 6E AX211 (CNVi)",            0x8086, 0x7AF0, 6, 0x000U, 0x024U },
    { "Intel(R) Wi-Fi 7 BE200",                    0x8086, 0x272B, 7, 0x000U, 0x024U }
};

__declspec(dllexport) const INTEL_WIFI_DESC* IntelWifiQueryDeviceTable(DWORD* outCount)
{
    if (outCount) *outCount = (DWORD)(sizeof(g_intelWifiDevices) / sizeof(g_intelWifiDevices[0]));
    return g_intelWifiDevices;
}

__declspec(dllexport) NTSTATUS DriverEntry(void* driverObject, void* registryPath)
{
    (void)driverObject;
    (void)registryPath;
    return STATUS_SUCCESS;
}

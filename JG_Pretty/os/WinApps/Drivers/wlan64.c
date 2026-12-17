/*
 * wlan64.c - Universal Laptop PCIe Wi-Fi Native PE32+ Driver (.sys)
 *            (Qualcomm Atheros / MediaTek / Broadcom Wireless Network Controllers)
 *
 * Paired with wlan64.inf for JG OS Device Manager (WinApps/devmgr.exe) laptop Wi-Fi binding.
 */

typedef unsigned short WORD;
typedef unsigned int   DWORD;
typedef long           NTSTATUS;

#define STATUS_SUCCESS 0L

typedef struct {
    const char* name;
    WORD        vendorId;
    WORD        deviceId;
    DWORD       wifiGen;
} WLAN_DESC;

static const WLAN_DESC g_wlanDevices[] = {
    { "Qualcomm Atheros QCA61x4A Wireless Network Adapter", 0x168C, 0x003E, 5 },
    { "Qualcomm Atheros QCA9377 Wireless Network Adapter",  0x168C, 0x0042, 5 },
    { "Qualcomm FastConnect 6900 (WCN6855) Wi-Fi 6E",       0x17CB, 0x1103, 6 },
    { "Qualcomm FastConnect 7800 (WCN7850) Wi-Fi 7",        0x17CB, 0x1107, 7 },
    { "MediaTek Wi-Fi 6 MT7921 Wireless LAN Card",          0x14C3, 0x7961, 6 },
    { "MediaTek Wi-Fi 6E MT7922 Wireless LAN Card",         0x14C3, 0x0616, 6 },
    { "MediaTek Wi-Fi 6 MT7921K (RZ608) Wireless LAN",      0x14C3, 0x0608, 6 },
    { "Broadcom BCM4352 802.11ac Wireless Network Adapter", 0x14E4, 0x43B1, 5 },
    { "Broadcom BCM4360 802.11ac Wireless Network Adapter", 0x14E4, 0x43A0, 5 }
};

__declspec(dllexport) const WLAN_DESC* WlanQueryDeviceTable(DWORD* outCount)
{
    if (outCount) *outCount = (DWORD)(sizeof(g_wlanDevices) / sizeof(g_wlanDevices[0]));
    return g_wlanDevices;
}

__declspec(dllexport) NTSTATUS DriverEntry(void* driverObject, void* registryPath)
{
    (void)driverObject;
    (void)registryPath;
    return STATUS_SUCCESS;
}

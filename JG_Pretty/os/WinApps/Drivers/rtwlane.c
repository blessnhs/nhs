/*
 * rtwlane.c - Realtek PCIe Wireless LAN (802.11ac / Wi-Fi 6 / Wi-Fi 6E) Native PE32+ Driver (.sys)
 *
 * Paired with rtwlane.inf for JG OS Device Manager (WinApps/devmgr.exe) laptop Wi-Fi binding.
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
} RTK_WIFI_DESC;

static const RTK_WIFI_DESC g_rtkWifiDevices[] = {
    { "Realtek RTL8188EE 802.11n PCIe Wireless Adapter",  0x10EC, 0x8179, 4 },
    { "Realtek RTL8723BE 802.11n PCIe Wireless Adapter",  0x10EC, 0xB723, 4 },
    { "Realtek RTL8723DE 802.11n PCIe Wireless Adapter",  0x10EC, 0xD723, 4 },
    { "Realtek RTL8821AE 802.11ac PCIe Wireless Adapter", 0x10EC, 0x8821, 5 },
    { "Realtek RTL8821CE 802.11ac PCIe Wireless Adapter", 0x10EC, 0xC821, 5 },
    { "Realtek RTL8822BE 802.11ac PCIe Wireless Adapter", 0x10EC, 0xB822, 5 },
    { "Realtek RTL8822CE 802.11ac PCIe Wireless Adapter", 0x10EC, 0xC822, 5 },
    { "Realtek RTL8852AE Wi-Fi 6 802.11ax PCIe Adapter",  0x10EC, 0x8852, 6 },
    { "Realtek RTL8852BE Wi-Fi 6 802.11ax PCIe Adapter",  0x10EC, 0xB852, 6 },
    { "Realtek RTL8852CE Wi-Fi 6E 802.11ax PCIe Adapter", 0x10EC, 0xC852, 6 },
    { "Realtek RTL8922AE Wi-Fi 7 802.11be PCIe Adapter",  0x10EC, 0x8922, 7 }
};

__declspec(dllexport) const RTK_WIFI_DESC* RtkWifiQueryDeviceTable(DWORD* outCount)
{
    if (outCount) *outCount = (DWORD)(sizeof(g_rtkWifiDevices) / sizeof(g_rtkWifiDevices[0]));
    return g_rtkWifiDevices;
}

__declspec(dllexport) NTSTATUS DriverEntry(void* driverObject, void* registryPath)
{
    (void)driverObject;
    (void)registryPath;
    return STATUS_SUCCESS;
}

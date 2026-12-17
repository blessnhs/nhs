/*
 * rtwlanu.c - Realtek AC1300 USB Wireless LAN (RTL8812BU / RTL8822BU / NEXTU)
 *             External Native PE32+ Driver (.sys) for JG OS
 *
 * Paired with rtwlanu.inf and WinApps/wifimgr.exe.
 * Covers NEXTU 1300Mbps Dual-Antenna USB Wi-Fi (NEXT-1305AC-AT / NEXT-1300WBT)
 * and compatible Realtek/MediaTek AC1300 USB adapters.
 */

typedef unsigned short WORD;
typedef unsigned int   DWORD;
typedef long           NTSTATUS;

#define STATUS_SUCCESS 0L

typedef struct {
    const char* name;
    WORD        vendorId;
    WORD        productId;
    WORD        chipFamily;   /* 8812, 8822, 8811, 7612 */
    WORD        maxMbps;
} RTK_USB_WIFI_DESC;

static const RTK_USB_WIFI_DESC g_rtkUsbWifiDevices[] = {
    { "NEXTU AC1300 Dual-Antenna USB Wi-Fi (RTL8812BU)",  0x0BDA, 0xB812, 8822, 1300 },
    { "Realtek RTL8822BU AC1300 Dual-Band USB Wi-Fi",     0x0BDA, 0xB82C, 8822, 1300 },
    { "Realtek RTL8822BU AC1300 USB Wi-Fi + BT Combo",    0x0BDA, 0xB82B, 8822, 1300 },
    { "Realtek RTL8812CU AC1300 Dual-Antenna USB Wi-Fi",  0x0BDA, 0xC812, 8822, 1300 },
    { "Realtek RTL8812AU AC1200 Dual-Antenna USB Wi-Fi",  0x0BDA, 0x8812, 8812, 1200 },
    { "Realtek RTL8814AU AC1900 USB Wireless Adapter",    0x0BDA, 0x8814, 8814, 1900 },
    { "Realtek RTL8811CU AC600 Dual-Band USB Wi-Fi",      0x0BDA, 0xC811, 8821,  600 },
    { "Realtek RTL8821CU Dual-Band USB Wi-Fi Adapter",    0x0BDA, 0xC820, 8821,  600 },
    { "Realtek RTL8821CU USB Wireless LAN Adapter",       0x0BDA, 0xC821, 8821,  600 },
    { "Realtek RTL8812BU OEM AC1300 USB Wi-Fi Adapter",   0x2357, 0x012D, 8822, 1300 },
    { "Realtek RTL8812BU Dual-Band AC1300 USB Adapter",   0x2357, 0x0115, 8822, 1300 },
    { "MediaTek MT7612U AC1300 Dual-Antenna USB Wi-Fi",   0x0E8D, 0x7612, 7612, 1300 }
};

__declspec(dllexport) const RTK_USB_WIFI_DESC* RtkUsbWifiQueryTable(DWORD* outCount)
{
    if (outCount) *outCount = (DWORD)(sizeof(g_rtkUsbWifiDevices) / sizeof(g_rtkUsbWifiDevices[0]));
    return g_rtkUsbWifiDevices;
}

__declspec(dllexport) NTSTATUS DriverEntry(void* driverObject, void* registryPath)
{
    (void)driverObject;
    (void)registryPath;
    return STATUS_SUCCESS;
}

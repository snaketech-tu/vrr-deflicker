#include "gpu.h"
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <cwchar>
#include <cwctype>

namespace gpu {
namespace {

// GUID_DEVCLASS_DISPLAY, the device class of display adapters
const GUID kDisplayClass = { 0x4d36e968, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };

Vendor FromId(const std::wstring& id) {
    if (id == L"10DE") return Vendor::Nvidia;
    if (id == L"1002") return Vendor::Amd;   // (1022 is AMD's CPUs and chipsets, never a display adapter)
    if (id == L"8086") return Vendor::Intel;
    return Vendor::Other;
}

std::wstring Upper(std::wstring text) {
    for (auto& c : text) c = (wchar_t)towupper(c);
    return text;
}

// The adapter's hardware ids, upper-case, most specific first ("PCI\VEN_10DE&DEV_2C05&SUBSYS_...").
std::vector<std::wstring> HardwareIds(HDEVINFO set, SP_DEVINFO_DATA* device) {
    std::vector<std::wstring> found;
    wchar_t ids[2048] = L"";
    if (!SetupDiGetDeviceRegistryPropertyW(set, device, SPDRP_HARDWAREID, nullptr, (BYTE*)ids, sizeof(ids) - 4, nullptr)) return found;
    for (const wchar_t* id = ids; *id; id += wcslen(id) + 1) found.push_back(Upper(id));
    return found;
}

// "PCI\VEN_10DE&DEV_2C05..." -> "10DE"; "" if the hardware ids name no vendor.
std::wstring VendorId(const std::vector<std::wstring>& ids) {
    for (const std::wstring& id : ids) {
        size_t at = id.find(L"VEN_");
        if (at != std::wstring::npos && at + 8 <= id.size()) return id.substr(at + 4, 4);
    }
    return L"";
}

// The hardware ids of the adapters that have a display on the desktop, as Windows' display
// list names them (upper-case).
std::vector<std::wstring> DrivingIds() {
    std::vector<std::wstring> ids;
    for (DWORD index = 0;; index++) {
        DISPLAY_DEVICEW device = {};
        device.cb = sizeof(device);
        if (!EnumDisplayDevicesW(nullptr, index, &device, 0)) break;
        if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) && device.DeviceID[0]) ids.push_back(Upper(device.DeviceID));
    }
    return ids;
}

// True if one of the adapter's hardware ids is one Windows' display list names, or one is
// the start of the other (the list may carry a longer or a shorter form).
bool Drives(const std::vector<std::wstring>& hardwareIds, const std::vector<std::wstring>& drivingIds) {
    for (const std::wstring& mine : hardwareIds)
        for (const std::wstring& theirs : drivingIds)
            if (!mine.empty() && !theirs.empty() && (mine.rfind(theirs, 0) == 0 || theirs.rfind(mine, 0) == 0)) return true;
    return false;
}

}  // namespace

std::vector<Adapter> List() {
    std::vector<Adapter> adapters;
    wchar_t test[16] = L"";
    bool testing = false, testIdle = false;
#ifdef VRRDEFLICKER_TEST   // only the test build (tests/wine_test.sh) reads these
    testing = GetEnvironmentVariableW(L"VRRDEFLICKER_TEST_GPU", test, 16) && test[0];
    wchar_t idle[4] = L"";
    testIdle = GetEnvironmentVariableW(L"VRRDEFLICKER_TEST_GPU_IDLE", idle, 4) && idle[0] == L'1';
#endif
    std::vector<std::wstring> driving = DrivingIds();
    HDEVINFO set = SetupDiGetClassDevsW(&kDisplayClass, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return adapters;
    SP_DEVINFO_DATA device = {};
    device.cbSize = sizeof(device);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &device); i++) {
        Adapter adapter;
        std::vector<std::wstring> ids = HardwareIds(set, &device);
        adapter.vendor = FromId(testing ? std::wstring(test) : VendorId(ids));
        adapter.drivesDisplay = !testIdle && Drives(ids, driving);
        ULONG status = 0, problem = 0;
        adapter.disabled = CM_Get_DevNode_Status(&status, &problem, device.DevInst, 0) == CR_SUCCESS && (status & DN_HAS_PROBLEM) &&
                           problem == CM_PROB_DISABLED;
        wchar_t name[256] = L"";
        if (SetupDiGetDeviceRegistryPropertyW(set, &device, SPDRP_DEVICEDESC, nullptr, (BYTE*)name, sizeof(name) - 2, nullptr))
            adapter.name = name;
        HKEY key = SetupDiOpenDevRegKey(set, &device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, KEY_READ);
        if (key != INVALID_HANDLE_VALUE) {
            wchar_t version[64] = L"";
            DWORD size = sizeof(version) - 2;
            if (RegQueryValueExW(key, L"DriverVersion", nullptr, nullptr, (BYTE*)version, &size) == ERROR_SUCCESS)
                adapter.driverVersion = version;
            RegCloseKey(key);
        }
        adapters.push_back(adapter);
    }
    SetupDiDestroyDeviceInfoList(set);
    return adapters;
}

bool Has(const std::vector<Adapter>& adapters, Vendor vendor, bool driving) {
    for (const Adapter& adapter : adapters)
        if (adapter.vendor == vendor && !adapter.disabled && (adapter.drivesDisplay || !driving)) return true;
    return false;
}

const wchar_t* VendorName(Vendor vendor) {
    switch (vendor) {
    case Vendor::Nvidia: return L"NVIDIA";
    case Vendor::Amd: return L"AMD";
    case Vendor::Intel: return L"Intel";
    case Vendor::Other: break;
    }
    return L"other";
}

}  // namespace gpu

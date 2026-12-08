#include "gpu.h"
#include <windows.h>
#include <setupapi.h>
#include <cwchar>
#include <cwctype>

namespace gpu {
namespace {

// GUID_DEVCLASS_DISPLAY, the device class of display adapters
const GUID kDisplayClass = { 0x4d36e968, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };

Vendor FromId(const std::wstring& id) {
    if (id == L"10DE") return Vendor::Nvidia;
    if (id == L"1002" || id == L"1022") return Vendor::Amd;
    if (id == L"8086") return Vendor::Intel;
    return Vendor::Other;
}

// "PCI\VEN_10DE&DEV_2C05..." -> "10DE"; "" if the hardware ids name no vendor.
std::wstring VendorId(HDEVINFO set, SP_DEVINFO_DATA* device) {
    wchar_t ids[2048] = L"";
    if (!SetupDiGetDeviceRegistryPropertyW(set, device, SPDRP_HARDWAREID, nullptr, (BYTE*)ids, sizeof(ids) - 4, nullptr)) return L"";
    for (const wchar_t* id = ids; *id; id += wcslen(id) + 1) {
        std::wstring upper = id;
        for (auto& c : upper) c = (wchar_t)towupper(c);
        size_t at = upper.find(L"VEN_");
        if (at != std::wstring::npos && at + 8 <= upper.size()) return upper.substr(at + 4, 4);
    }
    return L"";
}

}  // namespace

std::vector<Adapter> List() {
    std::vector<Adapter> adapters;
    wchar_t test[16] = L"";
    bool testing = GetEnvironmentVariableW(L"VRRDEFLICKER_TEST_GPU", test, 16) && test[0];
    HDEVINFO set = SetupDiGetClassDevsW(&kDisplayClass, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return adapters;
    SP_DEVINFO_DATA device = {};
    device.cbSize = sizeof(device);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &device); i++) {
        Adapter adapter;
        adapter.vendor = FromId(testing ? std::wstring(test) : VendorId(set, &device));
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

bool Has(const std::vector<Adapter>& adapters, Vendor vendor) {
    for (const Adapter& adapter : adapters)
        if (adapter.vendor == vendor) return true;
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

#include "lfc.h"
#include "core.h"
#include "util.h"
#include <windows.h>
#include <setupapi.h>
#include <process.h>
#include <shellapi.h>
#include <cwchar>
#include <vector>

namespace lfc {
namespace {

const wchar_t* kValueName = L"vrrFrameSplitBehavior";
// GUID_DEVCLASS_DISPLAY, the device class of display adapters
const GUID kDisplayClass = { 0x4d36e968, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };

// The vendor id the adapters are matched by. NVIDIA's is 10DE. The end-to-end test runs on
// Wine's emulated adapter, whose id it passes in VRRDEFLICKER_TEST_VENDOR.
std::wstring VendorTag() {
    wchar_t test[16] = L"";
    if (GetEnvironmentVariableW(L"VRRDEFLICKER_TEST_VENDOR", test, 16) && test[0]) return std::wstring(L"VEN_") + test;
    return L"VEN_10DE";
}

bool IsNvidia(HDEVINFO set, SP_DEVINFO_DATA* device, const std::wstring& tag) {
    wchar_t ids[2048] = L"";
    if (!SetupDiGetDeviceRegistryPropertyW(set, device, SPDRP_HARDWAREID, nullptr, (BYTE*)ids, sizeof(ids) - 4, nullptr)) return false;
    for (const wchar_t* id = ids; *id; id += wcslen(id) + 1) {
        std::wstring upper = id;
        for (auto& c : upper) c = (wchar_t)towupper(c);
        if (upper.find(tag) != std::wstring::npos) return true;
    }
    return false;
}

// Calls `fn(set, device)` for every NVIDIA display adapter that is present.
template <class Fn>
int ForEachAdapter(Fn fn) {
    HDEVINFO set = SetupDiGetClassDevsW(&kDisplayClass, nullptr, nullptr, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return 0;
    std::wstring tag = VendorTag();
    int count = 0;
    SP_DEVINFO_DATA device = {};
    device.cbSize = sizeof(device);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &device); i++) {
        if (!IsNvidia(set, &device, tag)) continue;
        count++;
        fn(set, &device);
    }
    SetupDiDestroyDeviceInfoList(set);
    return count;
}

// The adapter's driver key (HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-...}\000N),
// where the driver reads its settings from.
HKEY OpenDriverKey(HDEVINFO set, SP_DEVINFO_DATA* device, REGSAM access) {
    HKEY key = SetupDiOpenDevRegKey(set, device, DICS_FLAG_GLOBAL, 0, DIREG_DRV, access);
    return key == INVALID_HANDLE_VALUE ? nullptr : key;
}

std::wstring DriverName(HDEVINFO set, SP_DEVINFO_DATA* device) {
    wchar_t name[256] = L"";
    if (!SetupDiGetDeviceRegistryPropertyW(set, device, SPDRP_DEVICEDESC, nullptr, (BYTE*)name, sizeof(name) - 2, nullptr)) return L"?";
    return name;
}

// Restarts the adapter so that its driver reads the registry again, as Device Manager does
// after a property change. False if Windows says only a reboot will do.
bool RestartAdapter(HDEVINFO set, SP_DEVINFO_DATA* device) {
    SP_PROPCHANGE_PARAMS change = {};
    change.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    change.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
    change.StateChange = DICS_PROPCHANGE;
    change.Scope = DICS_FLAG_CONFIGSPECIFIC;
    change.HwProfile = 0;
    if (!SetupDiSetClassInstallParamsW(set, device, &change.ClassInstallHeader, sizeof(change))) return false;
    if (!SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, set, device)) return false;
    SP_DEVINSTALL_PARAMS_W params = {};
    params.cbSize = sizeof(params);
    if (SetupDiGetDeviceInstallParamsW(set, device, &params) && (params.Flags & (DI_NEEDREBOOT | DI_NEEDRESTART))) return false;
    return true;
}

}  // namespace

State Read() {
    State state;
    state.adapters = ForEachAdapter([&](HDEVINFO set, SP_DEVINFO_DATA* device) {
        HKEY key = OpenDriverKey(set, device, KEY_READ);
        if (!key) return;
        DWORD value = 0, size = sizeof(value), type = 0;
        bool present = RegQueryValueExW(key, kValueName, nullptr, &type, (BYTE*)&value, &size) == ERROR_SUCCESS &&
                       (type == REG_DWORD || type == REG_BINARY) && size == sizeof(value);
        if (core::FrameSplitFixed(present, value)) state.fixed++;
        if (state.driverVersion.empty()) {   // the first adapter speaks for the rest
            state.valuePresent = present;
            state.value = present ? value : 0;
            wchar_t version[64] = L"";
            DWORD versionSize = sizeof(version) - 2;
            if (RegQueryValueExW(key, L"DriverVersion", nullptr, nullptr, (BYTE*)version, &versionSize) == ERROR_SUCCESS)
                state.driverVersion = version;
            if (state.driverVersion.empty()) state.driverVersion = L"?";
        }
        RegCloseKey(key);
    });
    return state;
}

bool IsHelperCommand(const wchar_t* commandLine) {
    return commandLine && (wcsstr(commandLine, L"--lfc-set ") || wcsstr(commandLine, L"--lfc-delete"));
}

int HelperMain(const wchar_t* commandLine) {
    bool remove = wcsstr(commandLine, L"--lfc-delete") != nullptr;
    uint32_t value = 0;
    if (!remove) value = (uint32_t)wcstoul(wcsstr(commandLine, L"--lfc-set ") + 10, nullptr, 16);
    if (!remove && !value) return kWriteFailed;
    bool written = true, restarted = true;
    int count = ForEachAdapter([&](HDEVINFO set, SP_DEVINFO_DATA* device) {
        std::wstring name = DriverName(set, device);
        HKEY key = OpenDriverKey(set, device, KEY_READ | KEY_SET_VALUE);
        LONG status = ERROR_ACCESS_DENIED;
        if (key) {
            status = remove ? RegDeleteValueW(key, kValueName) : RegSetValueExW(key, kValueName, 0, REG_DWORD, (const BYTE*)&value, sizeof(value));
            if (remove && status == ERROR_FILE_NOT_FOUND) status = ERROR_SUCCESS;
            RegCloseKey(key);
        }
        if (status != ERROR_SUCCESS) {
            Log(L"helper: %ls: could not %ls %ls (error %ld)", name.c_str(), remove ? L"delete" : L"write", kValueName, status);
            written = false;
            return;
        }
        if (remove) Log(L"helper: %ls: %ls deleted, the driver uses its own value again", name.c_str(), kValueName);
        else Log(L"helper: %ls: %ls = 0x%08X", name.c_str(), kValueName, value);
        bool ok = RestartAdapter(set, device);
        Log(L"helper: %ls: driver restart %ls (error %lu)", name.c_str(), ok ? L"done" : L"not possible, takes effect after a restart of Windows",
            ok ? 0 : GetLastError());
        restarted = restarted && ok;
    });
    if (!count) {
        Log(L"helper: no NVIDIA display adapter found");
        return kNoAdapter;
    }
    if (!written) return kWriteFailed;
    return restarted ? kDone : kNeedsReboot;
}

std::wstring SetArguments(uint32_t value) {
    wchar_t text[32];
    swprintf(text, 32, L"--lfc-set %08X", value);
    return text;
}

std::wstring DeleteArguments() { return L"--lfc-delete"; }

namespace {
struct Waiter { HANDLE process; HWND window; UINT message; };

unsigned __stdcall Wait(void* arg) {
    Waiter* waiter = (Waiter*)arg;
    WaitForSingleObject(waiter->process, INFINITE);
    DWORD code = kNotStarted;
    if (!GetExitCodeProcess(waiter->process, &code)) code = kNotStarted;
    CloseHandle(waiter->process);
    PostMessageW(waiter->window, waiter->message, (WPARAM)code, 0);
    delete waiter;
    return 0;
}
}  // namespace

bool StartHelper(HWND window, UINT message, const std::wstring& arguments, int* result) {
    std::wstring exe = ExePath();
    SHELLEXECUTEINFOW info = {};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.hwnd = window;
    info.lpVerb = L"runas";   // the administrator prompt
    info.lpFile = exe.c_str();
    info.lpParameters = arguments.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info) || !info.hProcess) {
        DWORD error = GetLastError();
        *result = error == ERROR_CANCELLED ? kCancelled : kNotStarted;
        Log(L"driver setting: helper %ls (error %lu)", error == ERROR_CANCELLED ? L"not started, the administrator prompt was declined" : L"could not be started", error);
        return false;
    }
    Log(L"driver setting: helper started with administrator rights: %ls", arguments.c_str());
    HANDLE thread = (HANDLE)_beginthreadex(nullptr, 0, Wait, new Waiter{ info.hProcess, window, message }, 0, nullptr);
    if (thread) CloseHandle(thread);
    return true;
}

}  // namespace lfc

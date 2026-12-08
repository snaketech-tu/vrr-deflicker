#include "config.h"
#include "core.h"
#include "util.h"
#include <windows.h>
#include <shlobj.h>

static const wchar_t* kSection = L"settings";
// Not Alt+F-key or Alt+letter: NVIDIA's and AMD's overlays use those. Not Shift+Tab or F12
// either (Steam), and nothing with the Windows key (Game Bar).
static const wchar_t* kDefaultHotkey = L"Ctrl+Alt+Shift+V";
static const wchar_t* kDefaultApps[] = {
    L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"discord.exe", L"code.exe",
    L"spotify.exe", L"slack.exe", L"ms-teams.exe", L"steamwebhelper.exe", L"claude.exe", L"obsidian.exe",
};

void Config::InitPaths() {
    wchar_t appData[MAX_PATH] = L".";
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData);
    std::wstring dir = std::wstring(appData) + L"\\VrrDeflicker";
    CreateDirectoryW(dir.c_str(), nullptr);
    appsPath = dir + L"\\apps.txt";
    iniPath = dir + L"\\settings.ini";
    logPath = dir + L"\\log.txt";
}

void Config::LoadSettings() {
    const wchar_t* ini = iniPath.c_str();
    auto number = [ini](const wchar_t* key, int fallback) { return (int)GetPrivateProfileIntW(kSection, key, fallback, ini); };
    auto text = [ini](const wchar_t* key) {
        wchar_t value[1024] = L"";
        GetPrivateProfileStringW(kSection, key, L"", value, 1024, ini);
        return std::wstring(value);
    };
    nvidiaFloor = number(L"nvidiaFloor", 1) != 0;
    nvidiaFloorDisplays = core::ParseIds(text(L"nvidiaFloorHeld"));
    nvidiaOwnIntervals = core::ParsePairs(text(L"nvidiaOwnInterval"));
    amdFix = number(L"amd", 0) != 0;
    amdOffDisplays = core::ParseIds(text(L"amdOff"));
    lfcFix = number(L"lfcFix", 0) != 0;
    lfcBefore = text(L"lfcBefore");
    lfcDriver = text(L"lfcDriver");
    lfcNoticed = text(L"lfcNoticed");
    welcomed = number(L"welcomed", 0) != 0;
    std::wstring keys = text(L"hotkey");
    hotkeyInFile = !keys.empty();
    if (!hotkeyInFile) keys = kDefaultHotkey;
    if (!core::ParseHotkey(keys, &hotkey)) {
        Log(L"settings: \"%ls\" is not a usable hotkey, using %ls", keys.c_str(), kDefaultHotkey);
        core::ParseHotkey(kDefaultHotkey, &hotkey);
    }
}

void Config::SaveSettings() const {
    auto put = [this](const wchar_t* key, const std::wstring& value) {
        WritePrivateProfileStringW(kSection, key, value.c_str(), iniPath.c_str());
    };
    put(L"nvidiaFloor", nvidiaFloor ? L"1" : L"0");
    put(L"nvidiaFloorHeld", core::FormatIds(nvidiaFloorDisplays));
    put(L"nvidiaOwnInterval", core::FormatPairs(nvidiaOwnIntervals));
    put(L"amd", amdFix ? L"1" : L"0");
    put(L"amdOff", core::FormatIds(amdOffDisplays));
    put(L"lfcFix", lfcFix ? L"1" : L"0");
    put(L"lfcBefore", lfcBefore);
    put(L"lfcDriver", lfcDriver);
    put(L"lfcNoticed", lfcNoticed);
    put(L"welcomed", welcomed ? L"1" : L"0");
    put(L"hotkey", core::FormatHotkey(hotkey));
}

void Config::LoadApps() {
    std::wstring text;
    if (!ReadTextFile(appsPath, text)) {
        apps.clear();
        for (const wchar_t* exe : kDefaultApps) apps.push_back({ exe, {} });   // desktop programs: steady
        SaveApps();
        return;
    }
    appsStamp_ = FileWriteTime(appsPath);
    apps = core::ParseAppList(text, Lower);
}

void Config::SaveApps() {
    WriteTextFile(appsPath, core::FormatAppList(apps, displayMinHz, displayMaxHz));
    appsStamp_ = FileWriteTime(appsPath);
}

bool Config::ReloadAppsIfChanged() {
    if (FileWriteTime(appsPath) == appsStamp_) return false;
    LoadApps();
    return true;
}

static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunValue = L"VrrDeflicker";

bool AutostartEnabled() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return false;
    bool enabled = RegQueryValueExW(key, kRunValue, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    RegCloseKey(key);
    return enabled;
}

static std::wstring AutostartCommand() { return L"\"" + ExePath() + L"\""; }

void RefreshAutostart() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_READ, &key) != ERROR_SUCCESS) return;
    wchar_t value[1024] = L"";
    DWORD size = sizeof(value) - sizeof(wchar_t), type = 0;
    LONG status = RegQueryValueExW(key, kRunValue, nullptr, &type, (BYTE*)value, &size);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || Lower(value) == Lower(AutostartCommand())) return;
    Log(L"start with Windows pointed at %ls; now at this exe", value);
    SetAutostart(true);
}

void SetAutostart(bool enabled) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_WRITE, &key) != ERROR_SUCCESS) return;
    if (enabled) {
        std::wstring command = AutostartCommand();
        RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE*)command.c_str(), (DWORD)((command.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, kRunValue);
    }
    RegCloseKey(key);
}

// Everything the app remembers between runs. Lives in %APPDATA%\VrrDeflicker.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core.h"

struct Config {
    std::wstring dirPath, appsPath, iniPath, logPath;

    // apps.txt: the programs to look after, and how far the refresh rate may drop for each
    std::vector<core::App> apps;
    unsigned displayMinHz = 0, displayMaxHz = 0;   // the display's VRR range, for the explanation in apps.txt

    // settings.ini
    bool nvidiaFloor = true;             // NVIDIA: hold the refresh floor while a listed program has focus
    core::Pairs nvidiaOwnIntervals;      // display id : the longest time between two refreshes (microseconds)
                                         // the display has by itself, to put back when the floor comes off
    std::vector<uint64_t> nvidiaFloorDisplays;   // displays holding our floor, owed their own range back
    bool amdFix = false;                 // AMD: switch FreeSync off while a listed program has focus
    std::vector<uint64_t> amdOffDisplays;        // displays whose FreeSync we switched off and still owe back
    bool lfcFix = false;                 // NVIDIA: the user wants the frame doubling setting (lfc.h) in the driver
    std::wstring lfcBefore;              // its value before the app first set it: hex, "none" if absent, "" if never set
    std::wstring lfcDriver;              // driver version seen at the last check, to notice updates
    std::wstring lfcNoticed;             // driver version for which the user was told the setting is gone
    bool welcomed = false;               // first-run note was shown
    core::Hotkey hotkey;                 // adds or removes the focused program; "hotkey=none" switches it off
    bool hotkeyInFile = false;           // settings.ini names a hotkey (if not, it is written there to be found)

    void InitPaths();                    // creates the folder
    void LoadSettings();
    void SaveSettings() const;           // writes the file only if something changed
    void LoadApps();                     // writes the default list on first run
    void SaveApps();
    bool ReloadAppsIfChanged();          // true if apps.txt was edited since the last load or save
    const core::App* FindApp(const std::wstring& exe) const { return core::FindApp(apps, exe); }

private:
    unsigned long long appsStamp_ = 0;
    mutable std::wstring savedSettings_;   // what settings.ini was last written with
};

bool AutostartEnabled();
void SetAutostart(bool enabled);
// If "Start with Windows" is on but points at another copy or place of the exe, points it here.
void RefreshAutostart();

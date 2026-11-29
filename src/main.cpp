// VRR De-Flickerer: a tray app that stops the brightness flicker VRR displays (G-SYNC,
// FreeSync) show while the focused program draws at a low or unsteady frame rate.
//
// While a program on the user's list has focus, the display is kept from following it:
//   NVIDIA: a refresh floor on the display. G-SYNC stays on, but the panel's refresh rate
//           cannot drop: not at all for desktop programs, not below a floor that leaves VRR
//           working for games (nvidia.h, core::FloorMode). No blanking, so it is on by default.
//   AMD:    FreeSync switched off on the display (amd.h). The screen may blank at each
//           switch, so the user has to opt in.
// And, opt-in, for games running near 60 fps on NVIDIA: a driver setting that makes frame
// doubling start only at the display's own minimum (lfc.h). Needs administrator rights and
// a driver restart, so it is a choice in the menu with an explanation first.
//
// This file is the app itself: tray icon, menu, hotkey, and following the focus.
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <string>
#include <vector>

#include "amd.h"
#include "config.h"
#include "core.h"
#include "lfc.h"
#include "nvidia.h"
#include "util.h"

namespace {

const wchar_t* kAppName = L"VRR De-Flickerer";
const wchar_t* kWindowClass = L"VrrDeflickerMain";
const wchar_t* kMutexName = L"VrrDeflickerSingleInstance";

const UINT WM_TRAY = WM_APP + 1;
const UINT WM_FOCUS_EVENT = WM_APP + 2;
const UINT WM_LFC_DONE = WM_APP + 3;     // the driver setting helper finished; wParam: lfc::Result
const int kHotkeyId = 1;
// The app sleeps until Windows reports a focus change. Two timers fill the gaps:
const UINT_PTR kSafetyTimerId = 1;          // slow and coalescable: edits to apps.txt, anything an event missed
const UINT kSafetyTimerMs = 2000;
const UINT_PTR kFollowUpTimerId = 2;        // quick, and only running while something is due soon
const UINT kFollowUpTimerMs = 250;
const uint64_t kSettleMs = 1000;            // how long after a focus change the focus is re-read
// The NVIDIA refresh floor is not a mode change, so it can follow the focus closely. The
// short release delay covers the moment Windows reports no window while focus moves.
const uint64_t kFloorEngageDelayMs = 0;
const uint64_t kFloorReleaseDelayMs = 1500;
// Switching FreeSync is a mode change, so quick visits should not cause one.
const uint64_t kAmdEngageDelayMs = 700;
const uint64_t kAmdReleaseDelayMs = 3000;

enum MenuId : UINT {
    ID_TOGGLE_PROGRAM = 100,
    ID_EDIT_LIST,
    ID_NVIDIA_FIX,
    ID_AMD_FIX,
    ID_LFC_FIX,
    ID_AUTOSTART,
    ID_OPEN_LOG,
    ID_EXIT,
    // One block of ids per program in the open menu: a floor mode (its enum value) or removing it.
    ID_PROGRAM_BASE = 1000,
};
const UINT kProgramIdBlock = 8;
const UINT kProgramRemove = 7;

struct App {
    HINSTANCE instance = nullptr;
    HWND window = nullptr;              // hidden owner of the tray icon
    NOTIFYICONDATAW tray = {};
    UINT taskbarCreated = 0;
    bool hotkeyOk = false;

    Config config;

    HWND focusedWindow = nullptr;
    DWORD focusedProcess = 0;
    std::wstring focusedExe;            // focused program, lower-case file name ("" for ourselves)
    std::wstring lastProgram;           // last focused program that is neither us nor the shell
    bool lastProgramFullscreen = false; // its window covered the whole screen, as a game's does
    std::vector<std::wstring> menuPrograms;   // the programs the open menu's id blocks stand for

    bool nvidiaPresent = false;         // an NVIDIA driver that can hold the refresh floor
    core::FocusHold floorHold{kFloorEngageDelayMs, kFloorReleaseDelayMs};
    core::Floor wantedFloor;            // the floor of the listed program that last had focus
    core::Floor appliedFloor;           // the floor the displays were last given
    nvidia::DisplayInfo display = {};   // the display the menu's numbers are worked out for (modeHz 0: none)
    bool amdPresent = false;            // an AMD driver that can switch FreeSync
    core::FocusHold amdHold{kAmdEngageDelayMs, kAmdReleaseDelayMs};
    bool amdWarned = false;
    lfc::State lfc;                     // the frame doubling driver setting on the NVIDIA adapters
    bool lfcBusy = false;               // its helper is running (and may be restarting the driver)
    bool lfcTurningOn = false;          // what the running helper does
    bool balloonReapplies = false;      // a click on the current notification sets the driver setting again

    std::wstring lastStatus;            // what was last written to the log about the focused program
    uint64_t settleUntil = 0;           // re-read the focus until then (GetTickCount64)
    bool followUpTimer = false;
};
App g;

std::wstring HotkeyText() { return core::FormatHotkey(g.config.hotkey); }
// While the driver setting's helper runs the driver may restart, so the floor waits.
bool NvidiaFixOn() { return g.nvidiaPresent && g.config.nvidiaFloor && !g.lfcBusy; }
bool AmdFixOn() { return g.amdPresent && g.config.amdFix; }
// The frame doubling driver setting is in place on every NVIDIA adapter.
bool LfcActive() { return g.lfc.adapters > 0 && g.lfc.fixed == g.lfc.adapters; }

// ---------------------------------------------------------------- tray icon

void SetTip(const std::wstring& fullText) {
    std::wstring text = fullText.substr(0, ARRAYSIZE(g.tray.szTip) - 1);
    if (text == g.tray.szTip) return;
    lstrcpynW(g.tray.szTip, text.c_str(), ARRAYSIZE(g.tray.szTip));
    g.tray.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g.tray);
}

void AddTrayIcon() {
    g.tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    Shell_NotifyIconW(NIM_ADD, &g.tray);
}

// A notification from the tray icon.
void Notify(const std::wstring& text, bool warning = false) {
    Log(L"notify: %ls", text.c_str());
    g.balloonReapplies = false;
    g.tray.uFlags = NIF_INFO;
    lstrcpynW(g.tray.szInfo, text.c_str(), ARRAYSIZE(g.tray.szInfo));
    lstrcpynW(g.tray.szInfoTitle, kAppName, ARRAYSIZE(g.tray.szInfoTitle));
    g.tray.dwInfoFlags = warning ? NIIF_WARNING : NIIF_INFO;
    Shell_NotifyIconW(NIM_MODIFY, &g.tray);
}

void ShowDialog(const std::wstring& text) {
    Log(L"dialog: %ls", text.c_str());
    MessageBoxW(nullptr, text.c_str(), kAppName, MB_OK | MB_SETFOREGROUND | MB_ICONINFORMATION);
}

// A question with Yes and No. VRRDEFLICKER_TEST_ANSWER (yes or no) answers it without
// showing it, for the end-to-end test.
bool AskYesNo(const std::wstring& text, bool warning = false) {
    Log(L"question: %ls", text.c_str());
    wchar_t test[8] = L"";
    bool yes;
    if (GetEnvironmentVariableW(L"VRRDEFLICKER_TEST_ANSWER", test, 8) && test[0]) yes = test[0] == L'y';
    else yes = MessageBoxW(nullptr, text.c_str(), kAppName, MB_YESNO | MB_SETFOREGROUND | (warning ? MB_ICONWARNING : MB_ICONQUESTION)) == IDYES;
    Log(L"answer: %ls", yes ? L"yes" : L"no");
    return yes;
}

// ---------------------------------------------------------------- focus tracking

// Windows' own surfaces: never worth listing, and focusing them should not count as
// "the program the user was just in".
bool IsShellProcess(const std::wstring& exe) {
    static const wchar_t* kShell[] = { L"explorer.exe", L"shellexperiencehost.exe", L"searchhost.exe", L"searchapp.exe",
                                       L"startmenuexperiencehost.exe", L"textinputhost.exe", L"lockapp.exe" };
    for (const wchar_t* name : kShell)
        if (exe == name) return true;
    return false;
}

// True for a window that fills its whole screen without being a maximised ordinary window:
// how games run, fullscreen or borderless.
bool LooksLikeGame(HWND window) {
    RECT area;
    MONITORINFO monitor = {};
    monitor.cbSize = sizeof(monitor);
    if (!window || IsZoomed(window) || !GetWindowRect(window, &area)) return false;
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
    const RECT& screen = monitor.rcMonitor;
    return area.left <= screen.left && area.top <= screen.top && area.right >= screen.right && area.bottom >= screen.bottom;
}

void ReadFocus() {
    HWND window = GetForegroundWindow();
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    // same window of the same process: the program has not changed, no need to look it up again
    if (window == g.focusedWindow && pid == g.focusedProcess && !g.focusedExe.empty()) return;
    g.focusedWindow = window;
    g.focusedProcess = pid;
    g.focusedExe = pid == GetCurrentProcessId() ? L"" : Lower(core::BaseName(WindowExePath(window)));
    if (!g.focusedExe.empty() && !IsShellProcess(g.focusedExe)) {
        g.lastProgram = g.focusedExe;
        g.lastProgramFullscreen = LooksLikeGame(window);
    }
}

// ---------------------------------------------------------------- NVIDIA: refresh floor

// Takes the refresh floor off every display we still owe it to.
void NvidiaRelease() {
    auto& owed = g.config.nvidiaFloorDisplays;
    if (owed.empty()) return;
    int error = 0;
    int restored = nvidia::FloorOff(&owed, g.config.nvidiaOwnIntervals, &error);
    Log(L"nvidia: refresh floor off for %d display(s), %d still owed, code %d", restored, (int)owed.size(), error);
    g.config.SaveSettings();
    if (restored < 0 || error)
        Notify(L"The NVIDIA driver did not take the refresh floor back (see the log). Restarting the app tries again.", true);
}

// Puts the floor the focused program wants on the displays, or changes the one they hold.
void NvidiaEngage() {
    g.appliedFloor = g.wantedFloor;
    int error = 0;
    int count = nvidia::FloorOn(g.appliedFloor, &g.config.nvidiaFloorDisplays, &g.config.nvidiaOwnIntervals, &error);
    g.config.SaveSettings();   // on disk before anything else, so a crash cannot strand the floor
    Log(L"nvidia: refresh floor on for %d display(s), code %d", count, error);
    if (count < 0) {
        g.nvidiaPresent = false;
        g.floorHold.Reset();
        Notify(L"The NVIDIA driver stopped answering, so the flicker fix is off until the app is restarted.", true);
    }
}

// While the floor is held: puts it back if the driver dropped it or the display changed mode.
void NvidiaKeep() {
    if (g.floorHold.Engaged() && !g.config.nvidiaFloorDisplays.empty()) nvidia::FloorKeep(g.appliedFloor, g.config.nvidiaOwnIntervals);
}

// Looks at the displays: for the log, and to pick the one the menu's numbers are for (one
// with G-SYNC on if there is one, the fastest of those).
void SurveyDisplays() {
    g.display = {};
    if (!g.nvidiaPresent) return;
    core::Pairs before = g.config.nvidiaOwnIntervals;
    for (const nvidia::DisplayInfo& display : nvidia::Survey(&g.config.nvidiaOwnIntervals)) {
        bool better = !g.display.modeHz || (display.vrr && !g.display.vrr) || (display.vrr == g.display.vrr && display.modeHz > g.display.modeHz);
        if (better) g.display = display;
    }
    if (g.config.nvidiaOwnIntervals != before) g.config.SaveSettings();
    g.config.displayMinHz = g.display.ownMinHz;
    g.config.displayMaxHz = g.display.modeHz;
}

// Whether the per-program floor choices can be offered: an NVIDIA display to work them out for.
bool FloorChoices() { return g.nvidiaPresent && g.display.modeHz != 0; }

unsigned FloorHzHere(const core::Floor& floor) { return core::FloorHz(floor, g.display.modeHz, g.display.ownMinHz); }

// False for a floor that changes nothing here because the display does not go lower anyway.
bool FloorUseful(core::FloorMode mode) { return FloorHzHere({ mode, 0 }) > g.display.ownMinHz; }

// "steady 165 Hz" or "never below 82 Hz"
std::wstring FloorShortText(const core::Floor& floor) {
    return (floor.mode == core::FloorMode::Steady ? L"steady " : L"never below ") + std::to_wstring(FloorHzHere(floor)) + L" Hz";
}

// The same with what it means for the user, for the menu.
std::wstring FloorMenuText(const core::Floor& floor) {
    std::wstring hz = std::to_wstring(FloorHzHere(floor));
    switch (floor.mode) {
    case core::FloorMode::Steady: return L"Steady " + hz + L" Hz: no flicker, no VRR (best for desktop programs)";
    case core::FloorMode::Game:
        if (LfcActive()) return L"Never below " + hz + L" Hz: VRR keeps working (for games that still flicker, e.g. on loading screens)";
        return L"Never below " + hz + L" Hz: VRR keeps working (best for games)";
    case core::FloorMode::Strong: return L"Never below " + hz + L" Hz: less flicker, VRR only above " + hz + L" fps";
    case core::FloorMode::Custom: return L"Never below " + hz + L" Hz (set by hand in the program list)";
    }
    return L"";
}

void SetNvidiaFix(bool enabled) {
    g.config.nvidiaFloor = enabled;
    g.config.SaveSettings();
    if (!enabled) {
        g.floorHold.Reset();
        NvidiaRelease();
    }
}

// ---------------------------------------------------------------- AMD: FreeSync switch

// Gives FreeSync back to every display we still owe it to.
void AmdRelease() {
    auto& owed = g.config.amdOffDisplays;
    if (owed.empty()) return;
    int count = (int)owed.size(), error = 0;
    int restored = AmdFreeSyncOn(owed.data(), &count, &error);
    Log(L"amd: FreeSync back on for %d display(s), %d still owed, code %d", restored, restored < 0 ? (int)owed.size() : count, error);
    if (restored >= 0) owed.resize(count);
    g.config.SaveSettings();
    if (restored < 0 || error) Notify(L"FreeSync could not be switched back on. Please check AMD Software > Gaming > Display.", true);
}

void AmdEngage() {
    unsigned long long ids[16];
    int error = 0;
    int count = AmdFreeSyncOff(ids, ARRAYSIZE(ids), &error);
    Log(L"amd: FreeSync off for %d display(s), code %d", count, error);
    if (count < 0) {
        g.amdPresent = false;
        g.amdHold.Reset();
        Notify(L"The AMD driver stopped answering, so the flicker fix is off until the app is restarted.", true);
        return;
    }
    auto& owed = g.config.amdOffDisplays;
    for (int i = 0; i < count; i++)
        if (std::find(owed.begin(), owed.end(), ids[i]) == owed.end()) owed.push_back(ids[i]);
    g.config.SaveSettings();   // on disk before anything else, so a crash cannot strand FreeSync off
    if (error && !g.amdWarned) {
        g.amdWarned = true;
        Notify(L"The AMD driver refused to switch FreeSync off (code " + std::to_wstring(error) + L").", true);
    }
}

void SetAmdFix(bool enabled) {
    g.config.amdFix = enabled;
    g.config.SaveSettings();
    if (enabled) {
        Notify(L"FreeSync now switches off while a listed program has focus and back on a few seconds after. "
               L"The screen may blank briefly at each switch.");
    } else {
        g.amdHold.Reset();
        AmdRelease();
        AmdShutdown();   // the driver library is only kept loaded while the fix is in use
    }
}

// ---------------------------------------------------------------- deciding what to do

void DriveHold(core::FocusHold& hold, bool listedFocused, void (*engage)(), void (*release)()) {
    switch (hold.Update(listedFocused, GetTickCount64())) {
    case core::FocusHold::Engage: engage(); break;
    case core::FocusHold::Release: release(); break;
    case core::FocusHold::None: break;
    }
}

// What is being done for the focused program, for the tooltip and the log.
std::wstring StatusText(const std::wstring& exe, bool listed) {
    if (!listed) return L"Idle";
    bool floorHeld = g.floorHold.Engaged() && !g.config.nvidiaFloorDisplays.empty();
    bool freeSyncOff = g.amdHold.Engaged() && !g.config.amdOffDisplays.empty();
    std::wstring floor = g.appliedFloor.mode == core::FloorMode::Steady
                             ? L"refresh rate held steady"
                             : L"refresh rate kept at " + std::to_wstring(FloorHzHere(g.appliedFloor)) + L" Hz or more";
    if (floorHeld && freeSyncOff) return exe + L": " + floor + L", FreeSync held off";
    if (floorHeld) return exe + L": " + floor;
    if (freeSyncOff) return exe + L": FreeSync held off";
    if (AmdFixOn() && g.amdHold.Pending()) return exe + L": FreeSync about to be switched off";
    if (!g.nvidiaPresent && !g.amdPresent) return exe + L": listed, but no NVIDIA or AMD driver was found";
    if (!NvidiaFixOn() && !AmdFixOn()) return exe + L": listed, but the fix is switched off";
    return exe + L": listed, but no display is in VRR mode";
}

void UpdateState() {
    ReadFocus();
    const core::App* app = g.config.FindApp(g.focusedExe);
    bool listed = app != nullptr;
    if (NvidiaFixOn()) {
        if (listed) g.wantedFloor = app->floor;
        DriveHold(g.floorHold, listed, NvidiaEngage, NvidiaRelease);
        // focus went straight to a program with another floor, or its floor was changed in the menu
        if (listed && g.floorHold.Engaged() && g.wantedFloor != g.appliedFloor) NvidiaEngage();
    }
    if (AmdFixOn()) DriveHold(g.amdHold, listed, AmdEngage, AmdRelease);

    std::wstring status = StatusText(g.focusedExe, listed);
    SetTip(std::wstring(kAppName) + L"\n" + status);
    if (status != g.lastStatus) {   // one log line per change, to see afterwards what was done when
        g.lastStatus = status;
        Log(L"focus: %ls", status.c_str());
    }

    // The quick timer runs only while something is due soon: an engage or release delay, or
    // a focus change that is still settling.
    bool followUp = (NvidiaFixOn() && g.floorHold.Pending()) || (AmdFixOn() && g.amdHold.Pending()) || GetTickCount64() < g.settleUntil;
    if (followUp != g.followUpTimer) {
        g.followUpTimer = followUp;
        if (followUp) SetTimer(g.window, kFollowUpTimerId, kFollowUpTimerMs, nullptr);
        else KillTimer(g.window, kFollowUpTimerId);
    }
}

// Adds the program to the list, or removes it if it is already there. A program that was
// running like a game starts with the floor for games, every other one with a steady rate.
void ToggleProgram(const std::wstring& exe, bool likeGame, bool fromHotkey = false) {
    if (exe.empty() || IsShellProcess(exe)) {
        MessageBeep(MB_ICONWARNING);
        Notify(L"Click into the program or game first, then press " + HotkeyText() + L".");
        return;
    }
    g.config.ReloadAppsIfChanged();
    auto& apps = g.config.apps;
    bool adding = !g.config.FindApp(exe);
    if (adding && likeGame && fromHotkey && LfcActive() && NvidiaFixOn()) {
        // A floor would bring frame doubling back above the display's minimum (see OnLfcDone).
        MessageBeep(MB_ICONASTERISK);
        Log(L"%ls not added: a game, and the frame doubling setting is on", exe.c_str());
        Notify(exe + L" was not added: \"Fix flicker in games near 60 fps\" already covers games. If it still flickers, "
               L"for example on loading screens, add it from the tray menu.");
        return;
    }
    core::Floor floor;
    if (likeGame && FloorChoices() && FloorUseful(core::FloorMode::Game)) floor.mode = core::FloorMode::Game;
    if (adding) apps.push_back({ exe, floor });
    else apps.erase(std::remove_if(apps.begin(), apps.end(), [&](const core::App& app) { return app.exe == exe; }), apps.end());
    g.config.SaveApps();
    Log(L"%ls %ls%ls", adding ? L"added" : L"removed", exe.c_str(), adding && floor.mode == core::FloorMode::Game ? L" as a game" : L"");
    MessageBeep(adding ? MB_OK : MB_ICONASTERISK);   // audible, because a game may hide notifications
    UpdateState();

    if (!adding) Notify(exe + L" removed from the list.");
    else if (NvidiaFixOn() && floor.mode == core::FloorMode::Game)
        Notify(exe + L" added as a game: while it has focus the refresh rate never drops below " + std::to_wstring(FloorHzHere(floor)) +
               L" Hz, and VRR keeps working. You can change this in the tray menu.");
    else if (NvidiaFixOn() || AmdFixOn()) Notify(exe + L" added. Its flicker is fixed while it has focus.");
    else if (g.nvidiaPresent || g.amdPresent) Notify(exe + L" added, but the fix is switched off. Switch it on in the tray menu.", true);
    else Notify(exe + L" added, but no NVIDIA or AMD driver was found, so there is nothing to fix it with.", true);
}

// Changes how far the refresh rate may drop for a listed program.
void SetProgramFloor(const std::wstring& exe, core::FloorMode mode) {
    g.config.ReloadAppsIfChanged();
    for (core::App& app : g.config.apps) {
        if (app.exe != exe) continue;
        app.floor = { mode, 0 };
        g.config.SaveApps();
        Log(L"%ls: %ls", exe.c_str(), FloorShortText(app.floor).c_str());
    }
    UpdateState();
}

void OpenInNotepad(const std::wstring& path) {
    ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + path + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
}

// Runs on either timer: picks up edits to apps.txt and anything no event announced, and
// drives the engage and release delays.
void OnTimer(UINT_PTR id) {
    if (g.config.ReloadAppsIfChanged()) Log(L"app list reloaded, %d programs", (int)g.config.apps.size());
    UpdateState();
    if (id == kSafetyTimerId) NvidiaKeep();
}


// ---------------------------------------------------------------- NVIDIA: when frame doubling starts

// The frame rates where this display starts and stops doubling frames with the driver's own
// setting, and the rate it only doubles below with the fix. Zeros if the range is unknown.
core::DoublingPoint OwnDoubling() {
    if (!FloorChoices()) return {};
    return core::DoublingFps(g.display.modeHz, g.display.ownMinHz, core::kFrameSplitDefault);
}

std::wstring Fps(double fps) { return std::to_wstring((int)(fps + 0.5)); }

// "54 to 57 fps" on this display, "about 60 fps" if its range is not known.
std::wstring OwnDoublingText() {
    core::DoublingPoint own = OwnDoubling();
    if (!own.starts) return L"about 60 fps";
    if (Fps(own.starts) == Fps(own.stops)) return Fps(own.starts) + L" fps";
    return Fps(own.starts) + L" to " + Fps(own.stops) + L" fps";
}

// Listed programs whose floor makes the driver double frames again below the floor's rate.
std::vector<std::wstring> ProgramsWithLowFloor() {
    std::vector<std::wstring> found;
    if (!FloorChoices()) return found;
    for (const core::App& app : g.config.apps)
        if (app.floor.mode != core::FloorMode::Steady && FloorHzHere(app.floor) > g.display.ownMinHz) found.push_back(app.exe);
    return found;
}

// Reads what the adapters have now. Notices a driver update, and a setting the user wants
// that is gone (a clean driver install removes it), and offers to set it again, once per
// driver version.
void CheckLfc() {
    if (g.lfcBusy) return;
    g.lfc = lfc::Read();
    if (!g.lfc.adapters) return;
    bool save = false;
    if (g.lfc.driverVersion != g.config.lfcDriver) {
        Log(L"driver setting: NVIDIA driver %ls%ls%ls; frame doubling setting %ls", g.lfc.driverVersion.c_str(),
            g.config.lfcDriver.empty() ? L"" : L", before ", g.config.lfcDriver.c_str(),
            LfcActive() ? L"set (doubles only below the display's minimum)" : g.lfc.valuePresent ? L"present, not the fix" : L"absent (the driver's own)");
        g.config.lfcDriver = g.lfc.driverVersion;
        save = true;
    }
    if (g.config.lfcFix && !LfcActive() && g.config.lfcNoticed != g.lfc.driverVersion) {
        g.config.lfcNoticed = g.lfc.driverVersion;
        save = true;
        Notify(L"The NVIDIA driver was updated or reinstalled, and that reset \"Fix flicker in games near 60 fps\". "
               L"Click here to set it again.", true);
        g.balloonReapplies = true;
    }
    if (save) g.config.SaveSettings();
}

// Starts the helper that writes (on) or deletes (off) the driver setting.
void RunLfcHelper(bool on) {
    if (on && g.config.lfcBefore.empty()) {   // the first time only: what to put back on undo
        wchar_t hex[16];
        swprintf(hex, 16, L"%08X", g.lfc.value);
        g.config.lfcBefore = g.lfc.valuePresent ? hex : L"none";
        Log(L"driver setting: before the change %ls (kept for the undo)", g.config.lfcBefore.c_str());
    }
    std::wstring arguments = lfc::DeleteArguments();
    uint32_t before = 0;
    if (on) arguments = lfc::SetArguments(core::kFrameSplitFix);
    else if (core::FrameSplitUndo(g.config.lfcBefore, &before)) arguments = lfc::SetArguments(before);
    // the floor comes off first: the driver restart would drop it anyway
    g.floorHold.Reset();
    NvidiaRelease();
    g.lfcBusy = true;
    g.lfcTurningOn = on;
    int result = 0;
    if (!lfc::StartHelper(g.window, WM_LFC_DONE, arguments, &result)) {
        g.lfcBusy = false;
        Notify(result == lfc::kCancelled ? L"Nothing was changed: Windows did not get administrator permission."
                                         : L"The driver setting could not be changed: the helper did not start (see the log).", true);
    }
}

// The menu item: explains what will happen, and asks.
void OnLfcCommand() {
    if (g.lfcBusy) { Notify(L"The driver setting is still being changed. This takes a few seconds."); return; }
    g.lfc = lfc::Read();
    if (!g.lfc.adapters) { Notify(L"No NVIDIA graphics card was found, so there is no driver setting to change.", true); return; }
    std::wstring range = OwnDoublingText();
    std::wstring minimum = FloorChoices() && g.display.ownMinHz ? std::to_wstring(g.display.ownMinHz) : L"";
    if (LfcActive()) {
        if (!AskYesNo(L"Go back to the NVIDIA driver's own frame doubling?\n\n"
                      L"Games running at " + range + L" can flicker again.\n\n"
                      L"Windows asks for administrator permission, and all screens go black for a few seconds while the "
                      L"graphics driver restarts. Close running games and videos first.\n\nUndo the setting now?")) return;
        RunLfcHelper(false);
        return;
    }
    std::wstring display = minimum.empty() || !OwnDoubling().starts
        ? L"On most fast displays the NVIDIA driver starts showing every frame twice at about 60 fps, long before the "
          L"display's own lowest refresh rate."
        : L"Your " + std::to_wstring(g.display.modeHz) + L" Hz display can go down to " + minimum + L" Hz, but the NVIDIA driver "
          L"starts showing every frame twice when a game drops below " + Fps(OwnDoubling().starts) + L" fps, and only stops again above " +
          Fps(OwnDoubling().stops) + L" fps.";
    std::wstring after = minimum.empty() ? L"only below the display's own lowest refresh rate, where it is needed"
                                         : L"only below " + minimum + L" fps, where it is needed";
    if (!AskYesNo(L"Fix flicker in games near 60 fps\n\n" + display + L" A game running near that keeps jumping between two "
                  L"refresh rates, about one and two times its frame rate, and an OLED panel shows every jump as a change in brightness.\n\n"
                  L"This changes a hidden setting of the graphics driver so that it doubles frames " + after + L".\n\n"
                  L"\x2022 It applies to all games and programs, also while this app is closed.\n"
                  L"\x2022 Windows asks for administrator permission.\n"
                  L"\x2022 The graphics driver restarts: all screens go black for a few seconds. Close running games and videos first.\n"
                  L"\x2022 You can undo it here at any time. A driver update can reset it; the app tells you when that happens.\n"
                  L"\x2022 The setting is not documented by NVIDIA. It comes from public analysis of the driver.\n\n"
                  L"Change the setting now?")) return;
    RunLfcHelper(true);
}

// The helper is done.
void OnLfcDone(int result) {
    g.lfcBusy = false;
    bool on = g.lfcTurningOn;
    Log(L"driver setting: helper finished with code %d", result);
    g.lfc = lfc::Read();
    g.config.lfcDriver = g.lfc.driverVersion;
    if (result == lfc::kDone || result == lfc::kNeedsReboot) {
        g.config.lfcFix = on;
        g.config.lfcNoticed.clear();
        if (!on) g.config.lfcBefore.clear();   // the next "on" notes the value afresh
    }
    g.config.SaveSettings();
    SurveyDisplays();
    UpdateState();
    std::wstring minimum = FloorChoices() && g.display.ownMinHz ? std::to_wstring(g.display.ownMinHz) + L" fps" : L"the display's own minimum";
    if (result == lfc::kNoAdapter) { Notify(L"No NVIDIA graphics card was found, so nothing was changed.", true); return; }
    if (result != lfc::kDone && result != lfc::kNeedsReboot) { Notify(L"The driver setting could not be changed (see the log).", true); return; }
    bool reboot = result == lfc::kNeedsReboot;
    std::wstring done = reboot ? L"The setting is saved, but the driver could not be restarted, so it takes effect after you restart Windows. "
                                 L"From then on, frames"
                               : L"Done: frames";
    if (!on) {
        Notify(reboot ? L"The driver's own frame doubling is back after you restart Windows: the driver could not be restarted now."
                      : L"Done: the NVIDIA driver uses its own frame doubling again.", reboot);
        return;
    }
    done += L" are only doubled below " + minimum + L".";
    std::vector<std::wstring> floored = ProgramsWithLowFloor();
    if (floored.empty()) {
        Notify(done + L" You can undo it in the tray menu.", reboot);
        return;
    }
    std::wstring names;
    for (const std::wstring& exe : floored) {
        const core::App* app = g.config.FindApp(exe);
        names += L"\n\x2022 " + exe + L" (" + FloorShortText(app->floor) + L")";
    }
    if (!AskYesNo(done + L"\n\n"
                  L"These programs on your list keep the refresh rate above a floor while they have focus:" + names + L"\n\n"
                  L"Below its floor the driver has to double frames again, so for these programs the switching comes back at the floor's "
                  L"rate instead of " + minimum + L".\n\nTake them off the list? You can add a game back if it still flickers, for "
                  L"example on loading screens."))
        return;
    g.config.ReloadAppsIfChanged();
    auto& apps = g.config.apps;
    apps.erase(std::remove_if(apps.begin(), apps.end(),
                              [&](const core::App& app) { return std::find(floored.begin(), floored.end(), app.exe) != floored.end(); }),
               apps.end());
    g.config.SaveApps();
    Log(L"removed %d program(s) with a floor from the list", (int)floored.size());
    UpdateState();
}

// ---------------------------------------------------------------- menu

// The submenu for one listed program: how far the refresh rate may drop while it has focus,
// and taking it off the list. `block` is its place in g.menuPrograms.
// One of a group of choices; the chosen one gets the round mark of a radio button.
void AppendChoice(HMENU menu, UINT id, const std::wstring& text, bool chosen) {
    MENUITEMINFOW item = {};
    item.cbSize = sizeof item;
    item.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING;
    item.fType = MFT_STRING | MFT_RADIOCHECK;
    item.fState = chosen ? MFS_CHECKED : MFS_UNCHECKED;
    item.wID = id;
    item.dwTypeData = const_cast<wchar_t*>(text.c_str());
    InsertMenuItemW(menu, (UINT)GetMenuItemCount(menu), TRUE, &item);
}

HMENU ProgramMenu(size_t block, const core::App& app, bool withHotkey) {
    HMENU menu = CreatePopupMenu();
    UINT base = ID_PROGRAM_BASE + (UINT)block * kProgramIdBlock;
    if (FloorChoices()) {
        std::wstring range = L"While it has focus, on your " + std::to_wstring(g.display.modeHz) + L" Hz display";
        if (g.display.ownMinHz) range += L" (which can go down to " + std::to_wstring(g.display.ownMinHz) + L" Hz)";
        AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, (range + L":").c_str());
        if (LfcActive() && app.floor.mode != core::FloorMode::Steady)
            AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"(With \"Fix flicker in games near 60 fps\" on, frames are doubled again below this floor)");
        for (core::FloorMode mode : { core::FloorMode::Steady, core::FloorMode::Game, core::FloorMode::Strong }) {
            bool chosen = app.floor.mode == mode;
            if (!chosen && mode != core::FloorMode::Steady && !FloorUseful(mode)) continue;   // would change nothing on this display
            AppendChoice(menu, base + (UINT)mode, FloorMenuText({ mode, 0 }), chosen);
        }
        if (app.floor.mode == core::FloorMode::Custom) AppendChoice(menu, 0, FloorMenuText(app.floor), true);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    std::wstring remove = L"Remove from the list";
    if (withHotkey) remove += L"\t" + HotkeyText();
    AppendMenuW(menu, MF_STRING, base + kProgramRemove, remove.c_str());
    return menu;
}

void ShowMenu() {
    static bool open = false;
    if (open) return;
    open = true;

    HMENU menu = CreatePopupMenu();
    auto note = [menu](const std::wstring& text) { AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, text.c_str()); };
    const auto& apps = g.config.apps;
    note(L"Watching " + std::to_wstring(apps.size()) + (apps.size() == 1 ? L" program" : L" programs"));
    if (!g.nvidiaPresent && !g.amdPresent) note(L"No NVIDIA or AMD driver found: nothing to fix flicker with");
    if (g.config.hotkey.key && !g.hotkeyOk) note(L"Hotkey " + HotkeyText() + L" is taken by another program");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    g.menuPrograms.clear();
    for (const core::App& app : apps) g.menuPrograms.push_back(app.exe);
    std::wstring hotkey = g.hotkeyOk ? L"\t" + HotkeyText() : L"";
    const core::App* last = g.config.FindApp(g.lastProgram);
    if (last && FloorChoices())   // the program the user was just in: its choices are one click away
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)ProgramMenu((size_t)(last - apps.data()), *last, g.hotkeyOk),
                    (last->exe + L": " + FloorShortText(last->floor)).c_str());
    else if (last) AppendMenuW(menu, MF_STRING, ID_TOGGLE_PROGRAM, (L"Remove " + g.lastProgram + L" from the list" + hotkey).c_str());
    else if (!g.lastProgram.empty()) AppendMenuW(menu, MF_STRING, ID_TOGGLE_PROGRAM, (L"Add " + g.lastProgram + L" to the list" + hotkey).c_str());

    if (FloorChoices() && !apps.empty()) {
        HMENU all = CreatePopupMenu();
        for (size_t i = 0; i < apps.size(); i++)
            AppendMenuW(all, MF_POPUP, (UINT_PTR)ProgramMenu(i, apps[i], false), (apps[i].exe + L"\t" + FloorShortText(apps[i].floor)).c_str());
        AppendMenuW(all, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(all, MF_STRING, ID_EDIT_LIST, L"Edit the list as text...");
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)all, L"Listed programs");
    } else {
        AppendMenuW(menu, MF_STRING, ID_EDIT_LIST, L"Edit program list...");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    // One switch per graphics driver found; the vendor is only named when there are two.
    bool both = g.nvidiaPresent && g.amdPresent;
    if (g.nvidiaPresent)
        AppendMenuW(menu, MF_STRING | (g.config.nvidiaFloor ? MF_CHECKED : 0), ID_NVIDIA_FIX,
                    both ? L"NVIDIA: fix flicker for listed programs" : L"Fix flicker for listed programs");
    if (g.amdPresent)
        AppendMenuW(menu, MF_STRING | (g.config.amdFix ? MF_CHECKED : 0), ID_AMD_FIX,
                    both ? L"AMD: fix flicker for listed programs (switches FreeSync off)"
                         : L"Fix flicker for listed programs (switches FreeSync off)");
    if (g.lfc.adapters) {
        std::wstring text = L"Fix flicker in games near 60 fps...";
        if (g.lfcBusy) text = L"Fix flicker in games near 60 fps: changing the driver setting...";
        else if (g.config.lfcFix && !LfcActive()) text = L"Fix flicker in games near 60 fps: reset by a driver update, click to set again...";
        AppendMenuW(menu, MF_STRING | (LfcActive() && !g.lfcBusy ? MF_CHECKED : 0) | (g.lfcBusy ? MF_GRAYED : 0), ID_LFC_FIX, text.c_str());
    }
    if (g.nvidiaPresent || g.amdPresent || g.lfc.adapters) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | (AutostartEnabled() ? MF_CHECKED : 0), ID_AUTOSTART, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, ID_OPEN_LOG, L"Open log");
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"Exit");

    POINT cursor;
    GetCursorPos(&cursor);
    SetForegroundWindow(g.window);   // otherwise the menu does not close on a click elsewhere
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, g.window, nullptr);
    PostMessageW(g.window, WM_NULL, 0, 0);
    DestroyMenu(menu);   // takes the submenus with it
    open = false;
}

// A click in a program's submenu. The program is looked up by name: the list may have
// changed since the menu was built.
void OnProgramCommand(UINT id) {
    size_t block = (id - ID_PROGRAM_BASE) / kProgramIdBlock;
    UINT action = (id - ID_PROGRAM_BASE) % kProgramIdBlock;
    if (block >= g.menuPrograms.size()) return;
    const std::wstring& exe = g.menuPrograms[block];
    if (!g.config.FindApp(exe)) return;
    if (action == kProgramRemove) ToggleProgram(exe, false);
    else if (action <= (UINT)core::FloorMode::Strong) SetProgramFloor(exe, (core::FloorMode)action);
}

void OnCommand(UINT id) {
    if (id >= ID_PROGRAM_BASE) { OnProgramCommand(id); return; }
    switch (id) {
    case ID_TOGGLE_PROGRAM: ToggleProgram(g.lastProgram, g.lastProgramFullscreen); break;
    case ID_EDIT_LIST: OpenInNotepad(g.config.appsPath); break;
    case ID_NVIDIA_FIX:
        SetNvidiaFix(!g.config.nvidiaFloor);
        UpdateState();
        break;
    case ID_AMD_FIX:
        SetAmdFix(!g.config.amdFix);
        UpdateState();
        break;
    case ID_LFC_FIX: OnLfcCommand(); break;
    case ID_AUTOSTART: SetAutostart(!AutostartEnabled()); break;
    case ID_OPEN_LOG: OpenInNotepad(g.config.logPath); break;
    case ID_EXIT: DestroyWindow(g.window); break;
    }
}

// ---------------------------------------------------------------- window

// Called by Windows (on our own thread, nothing is injected into other programs) when the
// focused window changes, or a window is restored, minimised or dropped after a move.
void CALLBACK OnFocusEvent(HWINEVENTHOOK, DWORD, HWND, LONG object, LONG, DWORD, DWORD) {
    if (object == OBJID_WINDOW) PostMessageW(g.window, WM_FOCUS_EVENT, 0, 0);
}

// Never leave the floor on or FreeSync off behind.
void ReleaseEverything() {
    NvidiaRelease();
    AmdRelease();
}

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_TRAY:
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_LBUTTONUP) ShowMenu();
        if (LOWORD(lParam) == NIN_BALLOONUSERCLICK && g.balloonReapplies) {
            g.balloonReapplies = false;
            OnLfcCommand();
        }
        return 0;
    case WM_LFC_DONE:
        OnLfcDone((int)wParam);
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(wParam));
        return 0;
    case WM_HOTKEY:
        ReadFocus();
        ToggleProgram(g.focusedExe, LooksLikeGame(g.focusedWindow), true);
        return 0;
    case WM_TIMER:
        OnTimer(wParam);
        return 0;
    case WM_FOCUS_EVENT:
        // While focus moves, Windows can briefly report no or the previous window, so the
        // focus is read again a few times over the next second.
        g.settleUntil = GetTickCount64() + kSettleMs;
        UpdateState();
        return 0;
    case WM_DISPLAYCHANGE:
        SurveyDisplays();
        CheckLfc();   // a driver update restarts the driver, which changes the display mode
        UpdateState();
        NvidiaKeep();   // a mode change can reset the floor, and a new refresh rate needs a new one
        return 0;
    case WM_ENDSESSION:
        if (wParam) ReleaseEverything();   // shutdown or sign-out
        return 0;
    case WM_DESTROY:
        ReleaseEverything();
        Shell_NotifyIconW(NIM_DELETE, &g.tray);
        PostQuitMessage(0);
        return 0;
    }
    if (g.taskbarCreated && message == g.taskbarCreated) AddTrayIcon();   // Explorer restarted
    return DefWindowProcW(window, message, wParam, lParam);
}

bool CreateTrayWindow() {
    WNDCLASSW windowClass = {};
    windowClass.hInstance = g.instance;
    windowClass.lpfnWndProc = WindowProc;
    windowClass.lpszClassName = kWindowClass;
    RegisterClassW(&windowClass);
    // an ordinary (never shown) top-level window, so it receives broadcasts such as
    // TaskbarCreated, WM_DISPLAYCHANGE and WM_ENDSESSION
    g.window = CreateWindowExW(0, kWindowClass, kAppName, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, g.instance, nullptr);
    if (!g.window) return false;

    g.tray.cbSize = sizeof(g.tray);
    g.tray.hWnd = g.window;
    g.tray.uID = 1;
    g.tray.uCallbackMessage = WM_TRAY;
    g.tray.hIcon = (HICON)LoadImageW(g.instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                     GetSystemMetrics(SM_CYSMICON), 0);
    if (!g.tray.hIcon) g.tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(g.tray.szTip, kAppName, ARRAYSIZE(g.tray.szTip));
    g.taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    AddTrayIcon();
    return true;
}

void ShowWelcome() {
    std::wstring text = L"VRR De-Flickerer now runs in the system tray, next to the clock.\n\n";
    if (g.hotkeyOk)
        text += L"\x2022 Click into a program or game that flickers and press " + HotkeyText() + L" to add it to the list. "
                L"Press it again to remove it. A few common programs are on the list already.\n";
    if (g.nvidiaPresent)
        text += L"\x2022 NVIDIA card found: while a listed program has focus, the refresh rate is held steady. "
                L"G-SYNC stays on and the screen does not blank.\n"
                L"\x2022 Games are treated differently, so they keep VRR: the refresh rate may still follow the game, it just "
                L"cannot drop low enough to flicker. A program you add while it runs fullscreen is taken for a game. "
                L"The tray menu shows the choice for every program and lets you change it.\n";
    if (g.amdPresent)
        text += L"\x2022 AMD card found: to use the fix, right-click the tray icon and tick \"Fix flicker for listed programs\". "
                L"FreeSync is then off while a listed program has focus, and the screen may blank briefly at each switch.\n";
    if (!g.nvidiaPresent && !g.amdPresent)
        text += L"\x2022 No NVIDIA or AMD graphics driver was found on this PC, so there is nothing to fix flicker with.\n";
    text += L"\x2022 Right-click the tray icon for the program list and the other options.";
    ShowDialog(text);
}

// Finds the drivers and puts right whatever an earlier run left behind.
void StartFixes() {
    g.nvidiaPresent = nvidia::Available();
    g.amdPresent = AmdAvailable() != 0;
    Log(L"started: %d programs, nvidia %d (refresh floor %ls), amd %d (FreeSync switch %ls)", (int)g.config.apps.size(),
        g.nvidiaPresent, g.config.nvidiaFloor ? L"on" : L"off", g.amdPresent, g.config.amdFix ? L"on" : L"off");
    if (g.nvidiaPresent && !g.config.nvidiaFloorDisplays.empty()) {
        Log(L"nvidia: a previous run ended while holding the refresh floor; taking it off");
        NvidiaRelease();
    }
    SurveyDisplays();
    if (!g.config.amdOffDisplays.empty()) {
        Log(L"amd: a previous run ended while holding FreeSync off; restoring it");
        AmdRelease();
    }
    if (!AmdFixOn()) AmdShutdown();   // the driver library is only kept loaded while the fix is in use
    CheckLfc();
}

// What the whole run cost, for the log.
void LogRunCost() {
    FILETIME created, exited, kernel, user, now;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) { Log(L"stopped"); return; }
    GetSystemTimeAsFileTime(&now);
    auto ticks = [](const FILETIME& t) { return ((unsigned long long)t.dwHighDateTime << 32) | t.dwLowDateTime; };
    Log(L"stopped after %.0f s, used %.2f s of CPU time", (ticks(now) - ticks(created)) / 1e7, (ticks(kernel) + ticks(user)) / 1e7);
}

int RunApp() {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        ShowDialog(L"VRR De-Flickerer is already running. Look for its icon in the system tray, next to the clock.");
        return 0;
    }
    g.config.LoadSettings();
    if (!g.config.hotkeyInFile) g.config.SaveSettings();   // so the hotkey can be found and changed there
    g.config.LoadApps();
    if (!CreateTrayWindow()) return 1;
    StartFixes();

    const core::Hotkey& hotkey = g.config.hotkey;
    if (hotkey.key) {
        g.hotkeyOk = RegisterHotKey(g.window, kHotkeyId, hotkey.modifiers | MOD_NOREPEAT, hotkey.key) != 0;
        if (!g.hotkeyOk) Log(L"hotkey %ls is taken by another program", HotkeyText().c_str());
    }

    // Out-of-context hooks: Windows calls us, nothing is loaded into other programs. Each
    // hook covers only the events needed, so the app is not woken for anything else.
    const DWORD events[][2] = { { EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND },
                                { EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND },
                                { EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND } };
    HWINEVENTHOOK hooks[ARRAYSIZE(events)];
    for (size_t i = 0; i < ARRAYSIZE(events); i++)
        hooks[i] = SetWinEventHook(events[i][0], events[i][1], nullptr, OnFocusEvent, 0, 0, WINEVENT_OUTOFCONTEXT);
    // a tolerance lets Windows fold this wake-up into ones it has anyway
    SetCoalescableTimer(g.window, kSafetyTimerId, kSafetyTimerMs, nullptr, kSafetyTimerMs / 2);
    UpdateState();

    if (!g.config.welcomed) {
        g.config.welcomed = true;
        g.config.SaveSettings();
        ShowWelcome();
    }

    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    for (HWINEVENTHOOK hook : hooks)
        if (hook) UnhookWinEvent(hook);
    AmdShutdown();
    if (mutex) CloseHandle(mutex);
    LogRunCost();
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR commandLine, int) {
    g.instance = instance;
    g.config.InitPaths();
    LogInit(g.config.logPath);
    if (lfc::IsHelperCommand(commandLine)) return lfc::HelperMain(commandLine);   // started by RunLfcHelper, elevated
    return RunApp();
}

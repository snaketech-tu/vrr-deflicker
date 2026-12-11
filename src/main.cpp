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
// This file is the app itself: tray icon, control panel content, hotkey, and following the
// focus. The panel and dialogs are drawn in ui.cpp.
#include <windows.h>
#include <shellapi.h>
#include <algorithm>
#include <string>
#include <vector>

#include "amd.h"
#include "config.h"
#include "core.h"
#include "gpu.h"
#include "lfc.h"
#include "nvidia.h"
#include "ui.h"
#include "util.h"
#include "version.h"

namespace {

const wchar_t* kAppName = L"VRR De-Flickerer";
const wchar_t* kWindowClass = L"VrrDeflickerMain";
const wchar_t* kMutexName = L"VrrDeflickerSingleInstance";

const UINT WM_TRAY = WM_APP + 1;
const UINT WM_FOCUS_EVENT = WM_APP + 2;
const UINT WM_SHOW_PANEL = WM_APP + 4;   // the exe was started again: open the control panel
const int kHotkeyId = 1;
// The app sleeps until Windows reports a focus change, an edit to apps.txt (a change
// notification on its folder) or the end of the driver setting's helper. Timers fill the gaps:
const UINT_PTR kSafetyTimerId = 1;          // slow and coalescable: anything an event missed, a held floor
const UINT kSafetyTimerMs = 5000;           // still in place, retrying a driver that stopped answering
const UINT_PTR kFollowUpTimerId = 2;        // one-shot, set for the next moment something is due
const UINT_PTR kTrayRetryTimerId = 3;       // the taskbar was not ready for the icon yet (early at sign-in)
const UINT kTrayRetryTimerMs = 2000;
const int kTrayRetries = 60;
// While focus moves, Windows can briefly report no or the previous window, so the focus is
// read again this long after a focus change.
const uint64_t kSettleStepsMs[] = { 250, 1000 };
// The NVIDIA driver library stays loaded this long after its last use, so going back and
// forth between programs does not load and start the driver every time.
const uint64_t kNvapiIdleMs = 60000;
// A driver that stopped answering is asked again after this long, twice as long each time.
const uint64_t kRetryFirstMs = 10000;
const uint64_t kRetryLongestMs = 300000;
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
const UINT kProgramExpand = 6;
const UINT kProgramRemove = 7;

struct App {
    HINSTANCE instance = nullptr;
    HWND window = nullptr;              // hidden owner of the tray icon
    NOTIFYICONDATAW tray = {};
    UINT taskbarCreated = 0;
    bool hotkeyOk = false;
    int trayRetries = 0;                // attempts left to add the tray icon

    Config config;

    HWND focusedWindow = nullptr;
    DWORD focusedProcess = 0;
    std::wstring focusedExe;            // focused program, lower-case file name ("" for ourselves)
    std::wstring focusedDevice;         // the monitor it is on, e.g. \\.\DISPLAY1
    std::wstring lastProgram;           // last focused program that is neither us nor the shell
    std::wstring lastProgramDevice;     // the monitor it was on
    bool lastProgramFullscreen = false; // its window covered the whole screen, as a game's does
    std::vector<std::wstring> menuPrograms;   // the programs the open panel's id blocks stand for
    std::wstring expandedProgram;       // the program whose choices the panel shows ("" none)

    std::vector<gpu::Adapter> gpus;     // the graphics cards in the PC, whatever their drivers can do
    bool nvidiaPresent = false;         // an NVIDIA driver that can hold the refresh floor
    nvidia::Status nvidiaStatus = nvidia::Status::NoDriver;
    int nvidiaDisplays = 0;             // displays an NVIDIA card drives
    int vrrDisplays = 0;                // of those, how many have G-SYNC on
    core::FocusHold floorHold{kFloorEngageDelayMs, kFloorReleaseDelayMs};
    core::Floor wantedFloor;            // the floor of the listed program that last had focus
    std::wstring wantedDevice;          // and the monitor it was on
    core::Floor appliedFloor;           // the floor last put on a display
    std::wstring appliedDevice;         // and that display
    std::vector<nvidia::DisplayInfo> displays;   // the NVIDIA displays, as last surveyed
    nvidia::DisplayInfo bestDisplay = {};        // one with G-SYNC on if there is one, the fastest of those (modeHz 0: none)
    bool amdPresent = false;            // an AMD driver that can switch FreeSync
    core::FocusHold amdHold{kAmdEngageDelayMs, kAmdReleaseDelayMs};
    bool amdWarned = false;
    bool amdRetry = false;              // the AMD driver stopped answering: it is asked again later
    uint64_t retryAt = 0, retryDelay = 0;   // when a driver that does not answer is asked again
    lfc::State lfc;                     // the frame doubling driver setting on the NVIDIA adapters
    bool lfcBusy = false;               // its helper is running (and may be restarting the driver)
    HANDLE lfcProcess = nullptr;        // the running helper; the message loop waits for it
    bool lfcTurningOn = false;          // what the running helper does
    bool lfcAsking = false;             // one of its questions is open: a second must not start
    bool balloonReapplies = false;      // a click on the current notification sets the driver setting again
    HANDLE appsWatch = INVALID_HANDLE_VALUE;   // change notification for the folder of apps.txt

    std::wstring lastStatus;            // what was last written to the log about the focused program
    uint64_t focusEventAt = 0;          // when focus last changed (GetTickCount64), to read it again shortly after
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

// Early at sign-in (started with Windows) the taskbar may not take icons yet, so a failed
// attempt is retried for a while. When Explorer restarts, TaskbarCreated adds it again.
void AddTrayIcon() {
    g.tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    if (Shell_NotifyIconW(NIM_ADD, &g.tray) || Shell_NotifyIconW(NIM_MODIFY, &g.tray)) {
        if (g.trayRetries) KillTimer(g.window, kTrayRetryTimerId);
        g.trayRetries = 0;
        return;
    }
    if (!g.trayRetries) {
        Log(L"the taskbar did not take the tray icon yet, trying again");
        g.trayRetries = kTrayRetries;
        SetTimer(g.window, kTrayRetryTimerId, kTrayRetryTimerMs, nullptr);
    }
}

void RetryTrayIcon() {
    if (g.trayRetries > 0 && --g.trayRetries > 0) { AddTrayIcon(); return; }
    KillTimer(g.window, kTrayRetryTimerId);
    Log(L"the taskbar never took the tray icon");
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

void ShowDialog(const std::wstring& title, const std::wstring& body) {
    Log(L"dialog: %ls. %ls", title.c_str(), body.c_str());
    ui::Dialog dialog;
    dialog.title = title;
    dialog.body = body;
    dialog.yes = L"Got it";
    ui::RunDialog(g.instance, dialog);
}

// A question with two buttons. In the test build (VRRDEFLICKER_TEST, see tests/wine_test.sh)
// VRRDEFLICKER_TEST_ANSWER (yes or no) answers it without showing it.
bool AskYesNo(const std::wstring& title, const std::wstring& body, const std::wstring& yesText, const std::wstring& noText,
              bool warning = false) {
    Log(L"question: %ls %ls", title.c_str(), body.c_str());
    bool yes;
#ifdef VRRDEFLICKER_TEST
    wchar_t test[8] = L"";
    if (GetEnvironmentVariableW(L"VRRDEFLICKER_TEST_ANSWER", test, 8) && test[0]) {
        yes = test[0] == L'y';
    } else
#endif
    {
        ui::ClosePanel();
        ui::Dialog dialog;
        dialog.title = title;
        dialog.body = body;
        dialog.yes = yesText;
        dialog.no = noText;
        dialog.warning = warning;
        yes = ui::RunDialog(g.instance, dialog);
    }
    Log(L"answer: %ls", yes ? L"yes" : L"no");
    return yes;
}

// How long the NVIDIA driver library stays loaded after its last use. The test build takes
// it from VRRDEFLICKER_TEST_NVAPI_IDLE_MS, so the tests need not wait a minute.
uint64_t NvapiIdleMs() {
#ifdef VRRDEFLICKER_TEST
    wchar_t test[16] = L"";
    if (GetEnvironmentVariableW(L"VRRDEFLICKER_TEST_NVAPI_IDLE_MS", test, 16) && test[0]) return (uint64_t)_wtoi(test);
#endif
    return kNvapiIdleMs;
}

// ---------------------------------------------------------------- focus tracking

// Windows' own surfaces: never worth listing, and focusing them should not count as
// "the program the user was just in".
bool IsShellProcess(const std::wstring& exe) {
    static const wchar_t* kShell[] = { L"explorer.exe", L"shellexperiencehost.exe", L"searchhost.exe", L"searchapp.exe",
                                       L"startmenuexperiencehost.exe", L"textinputhost.exe", L"lockapp.exe",
                                       L"applicationframehost.exe" };   // a Store app's frame whose app was not found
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
    g.focusedDevice = MonitorDevice(window);   // every time: the window may have been moved to another monitor
    // Same window of the same process: the program has not changed, no need to look it up
    // again, also when it could not be read. Only a Store app's frame is looked at again
    // until the app inside it shows up.
    if (window == g.focusedWindow && pid == g.focusedProcess && g.focusedExe != L"applicationframehost.exe") {
        if (!g.focusedExe.empty() && g.focusedExe == g.lastProgram) g.lastProgramDevice = g.focusedDevice;
        return;
    }
    g.focusedWindow = window;
    g.focusedProcess = pid;
    g.focusedExe = pid == GetCurrentProcessId() ? L"" : Lower(core::BaseName(WindowExePath(window)));
    if (!g.focusedExe.empty() && !IsShellProcess(g.focusedExe)) {
        g.lastProgram = g.focusedExe;
        g.lastProgramDevice = g.focusedDevice;
        g.lastProgramFullscreen = LooksLikeGame(window);
    }
}

// True for a window the user is not looking at although it counts as visible: on another
// virtual desktop, or a suspended Store app. DWM says so; without it nothing is cloaked.
bool Cloaked(HWND window) {
    typedef HRESULT(WINAPI * GetAttributeFn)(HWND, DWORD, void*, DWORD);
    static GetAttributeFn get = [] {
        HMODULE dwm = LoadLibraryExW(L"dwmapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        return dwm ? (GetAttributeFn)(void*)GetProcAddress(dwm, "DwmGetWindowAttribute") : nullptr;
    }();
    const DWORD kDwmCloaked = 14;   // DWMWA_CLOAKED
    DWORD cloaked = 0;
    return get && SUCCEEDED(get(window, kDwmCloaked, &cloaked, sizeof cloaked)) && cloaked;
}

// When no program has taken focus since the app started (it was started from Explorer or at
// sign-in, and the panel opened right after), the program the user was in is the topmost
// window of another program in Windows' z-order. Ordinary windows only: visible, not
// minimised, not a tool window or a dialog owned by another, and with a title.
void GuessLastProgram() {
    if (!g.lastProgram.empty()) return;
    EnumWindows([](HWND window, LPARAM) -> BOOL {
        if (!IsWindowVisible(window) || IsIconic(window) || GetWindow(window, GW_OWNER) || !GetWindowTextLengthW(window)) return TRUE;
        if ((GetWindowLongW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) || Cloaked(window)) return TRUE;
        RECT area;
        if (!GetWindowRect(window, &area) || area.right <= area.left || area.bottom <= area.top) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (pid == GetCurrentProcessId()) return TRUE;
        std::wstring exe = Lower(core::BaseName(WindowExePath(window)));
        if (exe.empty() || IsShellProcess(exe)) return TRUE;
        g.lastProgram = exe;
        g.lastProgramDevice = MonitorDevice(window);
        g.lastProgramFullscreen = LooksLikeGame(window);
        return FALSE;
    }, 0);
    if (!g.lastProgram.empty()) Log(L"panel: no program had focus since the start; offering %ls, the topmost one", g.lastProgram.c_str());
}

// ---------------------------------------------------------------- what the PC can do

// Why a vendor's fix is not available although its card may be there, in a short form for
// status lines ("the NVIDIA driver is too old") and a long one that says what to do. Empty
// when the fix is available or there is no such card.
struct Reason { std::wstring brief, advice; };

Reason NvidiaMissing() {
    if (g.nvidiaPresent) return {};
    switch (g.nvidiaStatus) {
    case nvidia::Status::TooOld:
        return { L"the NVIDIA driver is too old",
                 L"Your NVIDIA driver is too old for this app. Install the current driver from nvidia.com; the app notices it "
                 L"by itself." };
    case nvidia::Status::NotAnswering:
        return { L"the NVIDIA driver does not answer",
                 L"The NVIDIA driver did not answer. Restarting Windows, or reinstalling the driver from nvidia.com, usually helps." };
    case nvidia::Status::Ready: return {};
    case nvidia::Status::NoDriver: break;
    }
    if (gpu::Has(g.gpus, gpu::Vendor::Nvidia))
        return { L"the NVIDIA driver is not installed",
                 L"An NVIDIA graphics card was found, but not NVIDIA's driver for it. Install the driver from nvidia.com; the app "
                 L"notices it by itself." };
    return {};
}

// Only for AMD graphics that a display is connected to: the graphics built into a Ryzen CPU
// are there on many PCs whose monitors are on another card, often without AMD's full driver.
// And never while the NVIDIA fix works: then there is nothing the user needs to do.
Reason AmdMissing() {
    if (g.amdPresent || g.nvidiaPresent || !gpu::Has(g.gpus, gpu::Vendor::Amd, true)) return {};
    return { L"the AMD driver is too old or not installed",
             L"An AMD graphics card was found, but its driver does not offer the interface this app uses (ADLX). Install the "
             L"current AMD Software: Adrenalin Edition from amd.com, then restart the app." };
}

// Why nothing at all can be fixed on this PC. Empty if some fix is available.
Reason NoFix() {
    if (g.nvidiaPresent || g.amdPresent) return {};
    Reason reason = NvidiaMissing();
    if (reason.brief.empty()) reason = AmdMissing();
    if (!reason.brief.empty()) return reason;
    if (gpu::Has(g.gpus, gpu::Vendor::Intel) && !gpu::Has(g.gpus, gpu::Vendor::Other))
        return { L"only Intel graphics were found",
                 L"Only Intel graphics were found. This app works with NVIDIA and AMD graphics cards, so it cannot reduce flicker on "
                 L"this PC." };
    return { L"no NVIDIA or AMD driver was found",
             L"No NVIDIA or AMD graphics driver was found, so there is nothing to reduce flicker with. This app works with NVIDIA "
             L"and AMD graphics cards." };
}

std::wstring Capitalized(std::wstring text) {
    if (!text.empty()) text[0] = towupper(text[0]);
    return text;
}

// Windows' real version (GetVersionEx is capped by the manifest), for the log.
std::wstring WindowsVersion() {
    typedef LONG(WINAPI * RtlGetVersionFn)(OSVERSIONINFOW*);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    auto get = ntdll ? (RtlGetVersionFn)(void*)GetProcAddress(ntdll, "RtlGetVersion") : nullptr;
    OSVERSIONINFOW info = {};
    info.dwOSVersionInfoSize = sizeof(info);
    if (!get || get(&info) != 0) return L"?";
    return std::to_wstring(info.dwMajorVersion) + L"." + std::to_wstring(info.dwMinorVersion) + L"." + std::to_wstring(info.dwBuildNumber);
}

// ---------------------------------------------------------------- drivers that stop answering

// A driver that did not answer (at logon, while it restarts) is asked again later, each time
// twice as long after the last try (RetryDrivers, on the safety timer).
void ScheduleDriverRetry() {
    g.retryDelay = g.retryDelay ? std::min(g.retryDelay * 2, kRetryLongestMs) : kRetryFirstMs;
    g.retryAt = GetTickCount64() + g.retryDelay;
}

// ---------------------------------------------------------------- NVIDIA: refresh floor

// Takes the refresh floor off every display we still owe it to.
void NvidiaRelease() {
    auto& owed = g.config.nvidiaFloorDisplays;
    if (owed.empty() || !g.nvidiaPresent) return;
    int error = 0;
    int restored = nvidia::FloorOff(&owed, &g.config.nvidiaOwnIntervals, &error);
    Log(L"nvidia: refresh floor off for %d display(s), %d still owed, code %d", restored, (int)owed.size(), error);
    g.config.SaveSettings();
    if (restored < 0 || error)
        Notify(L"The NVIDIA driver did not take the refresh floor back (see the log). The app tries again when the displays change.", true);
}

// Puts the floor the focused program wants on the display it is on, or changes the one held.
void NvidiaEngage() {
    g.appliedFloor = g.wantedFloor;
    g.appliedDevice = g.wantedDevice;
    int error = 0;
    int count = nvidia::FloorOn(g.appliedFloor, g.appliedDevice, &g.config.nvidiaFloorDisplays, &g.config.nvidiaOwnIntervals, &error);
    g.config.SaveSettings();   // on disk before anything else, so a crash cannot strand the floor
    Log(L"nvidia: refresh floor on for %d display(s) (%ls), code %d", count, g.appliedDevice.empty() ? L"all" : g.appliedDevice.c_str(),
        error);
    if (count < 0) {
        g.nvidiaPresent = false;
        g.nvidiaStatus = nvidia::Status::NotAnswering;
        g.floorHold.Reset();
        ScheduleDriverRetry();
        Notify(L"The NVIDIA driver stopped answering, so the flicker fix is paused. The app asks it again every few seconds "
               L"to minutes, and when the driver restarts.", true);
    }
}

// While the floor is held: puts it back if the driver dropped it or the display changed mode.
void NvidiaKeep() {
    if (g.nvidiaPresent && g.floorHold.Engaged() && !g.config.nvidiaFloorDisplays.empty())
        nvidia::FloorKeep(g.appliedFloor, g.config.nvidiaOwnIntervals);
}

// Looks at the displays: for the log, and for the numbers the panel shows.
void SurveyDisplays() {
    g.displays.clear();
    g.bestDisplay = {};
    g.nvidiaDisplays = g.vrrDisplays = 0;
    if (!g.nvidiaPresent) return;
    core::Pairs before = g.config.nvidiaOwnIntervals;
    g.displays = nvidia::Survey(&g.config.nvidiaOwnIntervals, g.config.nvidiaFloorDisplays);
    for (const nvidia::DisplayInfo& display : g.displays) {
        g.nvidiaDisplays++;
        if (display.vrr) g.vrrDisplays++;
        const nvidia::DisplayInfo& best = g.bestDisplay;
        bool better = !best.modeHz || (display.vrr && !best.vrr) || (display.vrr == best.vrr && display.modeHz > best.modeHz);
        if (better) g.bestDisplay = display;
    }
    if (g.config.nvidiaOwnIntervals != before) g.config.SaveSettings();
    g.config.displayMinHz = g.bestDisplay.ownMinHz;
    g.config.displayMaxHz = g.bestDisplay.modeHz;
    if (!g.nvidiaDisplays) Log(L"nvidia: no display is connected to an NVIDIA card");
    else if (!g.vrrDisplays) Log(L"nvidia: no display is in G-SYNC mode");
}

// Why the NVIDIA fix has nothing to act on although the driver is there, for the panel.
std::wstring NvidiaDisplayProblem() {
    if (!g.nvidiaPresent) return L"";
    if (!g.nvidiaDisplays)
        return L"None of your displays is connected to the NVIDIA graphics card, so the NVIDIA fix has nothing to act on. On many "
               L"laptops the built-in screen runs through the integrated graphics. A monitor plugged into a port that is wired to "
               L"the NVIDIA card works, and so does the built-in screen if the laptop can switch it to the NVIDIA card (often called "
               L"MUX switch or Advanced Optimus).";
    if (!g.vrrDisplays)
        return L"G-SYNC is not switched on for any display, so there is no VRR flicker to reduce. If your display supports it, "
               L"switch it on in NVIDIA Control Panel under Display > Set up G-SYNC.";
    return L"";
}

// The NVIDIA display on that monitor, or the best one if it is not one of them.
const nvidia::DisplayInfo& DisplayOn(const std::wstring& device) {
    for (const nvidia::DisplayInfo& display : g.displays)
        if (!device.empty() && lstrcmpiW(display.device.c_str(), device.c_str()) == 0) return display;
    return g.bestDisplay;
}

// The display the panel's numbers are worked out for: the one the program the user was just
// in is on. The floor goes on that program's display only.
const nvidia::DisplayInfo& PanelDisplay() { return DisplayOn(g.lastProgramDevice); }

// Whether the per-program floor choices can be offered: an NVIDIA display to work them out for.
bool FloorChoices() { return g.nvidiaPresent && PanelDisplay().modeHz != 0; }

unsigned FloorHzOn(const nvidia::DisplayInfo& display, const core::Floor& floor) {
    return core::FloorHz(floor, display.modeHz, display.ownMinHz);
}
unsigned FloorHzHere(const core::Floor& floor) { return FloorHzOn(PanelDisplay(), floor); }

// False for a floor that changes nothing here because the display does not go lower anyway.
bool FloorUseful(core::FloorMode mode) { return FloorHzHere({ mode, 0 }) > PanelDisplay().ownMinHz; }

// "steady 165 Hz" or "never below 82 Hz"
std::wstring FloorShortText(const core::Floor& floor) {
    return (floor.mode == core::FloorMode::Steady ? L"steady " : L"never below ") + std::to_wstring(FloorHzHere(floor)) + L" Hz";
}

// A floor choice as the panel shows it: what it is, and what it means for the user.
void FloorChoiceText(const core::Floor& floor, std::wstring* title, std::wstring* text) {
    unsigned floorHz = FloorHzHere(floor);
    std::wstring hz = std::to_wstring(floorHz);
    // Above half the full rate, a frame rate between half the full rate and the floor has no
    // multiple left in the range the display may use, so it is paced as without VRR.
    std::wstring uneven = core::FloorKeepsVrr(floorHz, PanelDisplay().modeHz)
                              ? L""
                              : L" From " + std::to_wstring(PanelDisplay().modeHz / 2) + L" to " + hz + L" fps, games may stutter.";
    *title = (floor.mode == core::FloorMode::Steady ? L"Steady " : L"Never below ") + hz + L" Hz";
    switch (floor.mode) {
    case core::FloorMode::Steady: *text = L"Least flicker. VRR pauses while it is in front. Best for desktop programs."; break;
    case core::FloorMode::Game:
        *text = LfcActive() ? L"For games that still flicker, for example on loading screens. VRR keeps working above " + hz +
                                  L" fps; below that, frames are doubled again."
                            : L"Best for games. VRR keeps working; the refresh rate just cannot drop to where flicker is worst.";
        break;
    case core::FloorMode::Strong: *text = L"Less flicker than the game choice, but VRR only works above " + hz + L" fps." + uneven; break;
    case core::FloorMode::Custom: *text = L"Set by hand in the program list file." + uneven; break;
    }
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
    if (owed.empty() || !g.amdPresent) return;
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
        g.amdRetry = true;
        g.amdHold.Reset();
        AmdShutdown();   // started afresh when it is asked again
        ScheduleDriverRetry();
        Notify(L"The AMD driver stopped answering, so the flicker fix is paused until it answers again.", true);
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

// ---------------------------------------------------------------- which drivers can be used

// Finds out which drivers can fix flicker. At start everything is asked and logged. Later, on
// a display change (which is what installing, updating or restarting a graphics driver looks
// like), only a driver that was not usable is asked again. True if that changed anything.
bool ProbeDrivers(bool atStart) {
    bool hadNvidia = g.nvidiaPresent, hadAmd = g.amdPresent, amdWasStuck = g.amdRetry;
    nvidia::Status nvidiaBefore = g.nvidiaStatus;
    if (!atStart && hadNvidia && hadAmd) return false;
    g.gpus = gpu::List();
    if (!hadNvidia) {
        g.nvidiaStatus = nvidia::Probe();
        g.nvidiaPresent = g.nvidiaStatus == nvidia::Status::Ready;
    }
    if (!hadAmd) {
        AmdShutdown();   // asks afresh
        g.amdPresent = AmdAvailable() != 0;
        if (!AmdFixOn()) AmdShutdown();   // the driver library is only kept loaded while the fix is in use
        if (g.amdPresent) g.amdRetry = false;
    }
    // A driver that is there but does not answer is asked again later; one that is not there
    // only shows up with a display change (which installing a driver brings).
    bool waiting = (!g.nvidiaPresent && g.nvidiaStatus == nvidia::Status::NotAnswering) || (!g.amdPresent && g.amdRetry);
    if (!waiting) g.retryAt = g.retryDelay = 0;
    else if (!g.retryAt) ScheduleDriverRetry();
    if (atStart) {
        for (const gpu::Adapter& adapter : g.gpus)
            Log(L"graphics card: %ls (%ls, driver %ls, %ls)", adapter.name.empty() ? L"?" : adapter.name.c_str(), gpu::VendorName(adapter.vendor),
                adapter.driverVersion.empty() ? L"unknown" : adapter.driverVersion.c_str(),
                adapter.disabled ? L"disabled" : adapter.drivesDisplay ? L"drives a display" : L"no display connected");
        if (g.gpus.empty()) Log(L"graphics card: none found");
        return false;
    }
    if (g.nvidiaPresent == hadNvidia && g.amdPresent == hadAmd) return false;
    Log(L"drivers changed: nvidia %d, amd %d", g.nvidiaPresent, g.amdPresent);
    if (g.nvidiaPresent && !hadNvidia) {
        Log(L"nvidia: the driver answers%ls", nvidiaBefore == nvidia::Status::NotAnswering ? L" again" : L"");
        Notify(L"The NVIDIA driver is ready: listed programs get their flicker reduced again.");
    } else if (g.amdPresent && !hadAmd) {
        Notify(amdWasStuck && g.config.amdFix ? L"The AMD driver answers again: listed programs get their flicker reduced again."
                                              : L"An AMD driver was found. Open the control panel to switch the fix on.");
    }
    return true;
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
                             : L"refresh rate kept at " + std::to_wstring(FloorHzOn(DisplayOn(g.appliedDevice), g.appliedFloor)) + L" Hz or more";
    if (floorHeld && freeSyncOff) return exe + L": " + floor + L", FreeSync held off";
    if (floorHeld) return exe + L": " + floor;
    if (freeSyncOff) return exe + L": FreeSync held off";
    if (AmdFixOn() && g.amdHold.Pending()) return exe + L": FreeSync about to be switched off";
    if (!g.nvidiaPresent && !g.amdPresent) return exe + L": listed, but " + NoFix().brief;
    if (!NvidiaFixOn() && !AmdFixOn()) return exe + L": listed, but the fix is switched off";
    if (NvidiaFixOn() && !AmdFixOn() && !g.nvidiaDisplays) return exe + L": listed, but no display is connected to the NVIDIA card";
    return exe + L": listed, but no display is in VRR mode";
}

// The next moment something is due without a focus change: an engage or release delay
// running out, or a second look at a focus that is still settling. 0 if nothing is.
uint64_t NextDue(uint64_t now) {
    uint64_t due = 0;
    auto sooner = [&](uint64_t at) { if (!due || at < due) due = at; };
    if (NvidiaFixOn() && g.floorHold.Pending()) sooner(now + g.floorHold.DueInMs(now));
    if (AmdFixOn() && g.amdHold.Pending()) sooner(now + g.amdHold.DueInMs(now));
    for (uint64_t step : kSettleStepsMs)
        if (g.focusEventAt && g.focusEventAt + step > now) { sooner(g.focusEventAt + step); break; }
    return due;
}

void UpdateState() {
    ReadFocus();
    const core::App* app = g.config.FindApp(g.focusedExe);
    bool listed = app != nullptr;
    if (NvidiaFixOn()) {
        if (listed) {
            g.wantedFloor = app->floor;
            g.wantedDevice = g.focusedDevice;
        }
        DriveHold(g.floorHold, listed, NvidiaEngage, NvidiaRelease);
        // focus went straight to a program with another floor or on another monitor, or its
        // floor was changed in the panel
        if (listed && g.floorHold.Engaged() && (g.wantedFloor != g.appliedFloor || g.wantedDevice != g.appliedDevice)) NvidiaEngage();
    }
    if (AmdFixOn()) DriveHold(g.amdHold, listed, AmdEngage, AmdRelease);

    std::wstring status = StatusText(g.focusedExe, listed);
    SetTip(std::wstring(kAppName) + L"\n" + status);
    if (status != g.lastStatus) {   // one log line per change, to see afterwards what was done when
        g.lastStatus = status;
        Log(L"focus: %ls", status.c_str());
    }

    // One timer, set for exactly the next moment something is due, rather than one that
    // keeps firing while anything is.
    uint64_t now = GetTickCount64();
    uint64_t due = NextDue(now);
    if (due) SetTimer(g.window, kFollowUpTimerId, (UINT)std::max<uint64_t>(due - now, USER_TIMER_MINIMUM), nullptr);
    else KillTimer(g.window, kFollowUpTimerId);
    nvidia::UnloadIfIdle(NvapiIdleMs());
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
        Notify(exe + L" was not added: \"Reduce flicker in games near 60 fps\" already covers games. If it still flickers, "
               L"for example on loading screens, add it from the control panel.");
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
               L" Hz, and VRR keeps working. You can change this in the control panel.");
    else if (NvidiaFixOn() || AmdFixOn()) Notify(exe + L" added. Its flicker is reduced while it has focus.");
    else if (g.nvidiaPresent || g.amdPresent) Notify(exe + L" added, but the fix is switched off. Switch it on in the control panel.", true);
    else Notify(exe + L" added, but " + NoFix().brief + L", so there is nothing to fix it with.", true);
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

void CheckLfc();
void RefreshPanel();

bool ReloadApps() {
    if (!g.config.ReloadAppsIfChanged()) return false;
    Log(L"app list reloaded, %d programs", (int)g.config.apps.size());
    return true;
}

// The folder of apps.txt changed (the log and settings.ini are there too).
void OnAppsFolderChanged() {
    if (!FindNextChangeNotification(g.appsWatch)) {
        FindCloseChangeNotification(g.appsWatch);
        g.appsWatch = INVALID_HANDLE_VALUE;   // the safety timer looks at the file instead
    }
    if (ReloadApps()) {
        UpdateState();
        RefreshPanel();
    }
}

// The displays changed (mode, G-SYNC switched, monitor connected, driver installed, restarted
// or updated) or the PC woke up.
void OnDisplaysChanged() {
    nvidia::UnloadIfIdle(0);   // a driver that was restarted is best started afresh
    ProbeDrivers(false);
    SurveyDisplays();
    CheckLfc();   // a driver update restarts the driver, which changes the display mode
    // A display that was not connected or not in VRR mode when its floor came off, or its
    // FreeSync was due back on, is owed that still: now may be the moment. (Not while the
    // driver setting's helper restarts the driver: OnLfcDone tries when it is done.)
    if (!g.floorHold.Engaged() && !g.lfcBusy) NvidiaRelease();
    if (!g.amdHold.Engaged() && g.amdPresent && !g.config.amdOffDisplays.empty()) {
        AmdRelease();
        if (!AmdFixOn()) AmdShutdown();
    }
    UpdateState();
    // While a listed program has focus: put the floor on again. A mode change can reset it,
    // a new refresh rate needs a new one, and G-SYNC may just have been switched on.
    if (NvidiaFixOn() && g.floorHold.Engaged()) {
        if (g.config.FindApp(g.focusedExe)) NvidiaEngage();
        else NvidiaKeep();
    }
}

// Asks a driver that did not answer again, when that is due.
void RetryDrivers() {
    if (!g.retryAt || GetTickCount64() < g.retryAt) return;
    g.retryAt = 0;   // ProbeDrivers schedules the next try if it is still needed
    OnDisplaysChanged();
    RefreshPanel();
}

// The follow-up timer drives the engage and release delays; the safety timer catches
// anything no event announced, checks a held floor, and asks a driver that stopped
// answering again.
void OnTimer(UINT_PTR id) {
    if (id == kTrayRetryTimerId) { RetryTrayIcon(); return; }
    if (id == kFollowUpTimerId) KillTimer(g.window, kFollowUpTimerId);   // one-shot: UpdateState sets the next
    if (id == kSafetyTimerId && g.appsWatch == INVALID_HANDLE_VALUE && ReloadApps()) RefreshPanel();   // no change notification
    UpdateState();
    if (id == kSafetyTimerId) {
        NvidiaKeep();
        RetryDrivers();
    }
}


// ---------------------------------------------------------------- NVIDIA: when frame doubling starts

// The frame rates where this display starts and stops doubling frames with the driver's own
// setting, and the rate it only doubles below with the fix. Zeros if the range is unknown.
core::DoublingPoint OwnDoubling() {
    if (!FloorChoices()) return {};
    return core::DoublingFps(PanelDisplay().modeHz, PanelDisplay().ownMinHz, core::kFrameSplitDefault);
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
        if (app.floor.mode != core::FloorMode::Steady && FloorHzHere(app.floor) > PanelDisplay().ownMinHz) found.push_back(app.exe);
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
        Notify(L"The NVIDIA driver was updated or reinstalled, and that reset \"Reduce flicker in games near 60 fps\". "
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
    g.lfcProcess = lfc::StartHelper(g.window, arguments, &result);   // the message loop waits for it
    if (!g.lfcProcess) {
        g.lfcBusy = false;
        Notify(result == lfc::kCancelled ? L"Nothing was changed: Windows did not get administrator permission."
                                         : L"The driver setting could not be changed: the helper did not start (see the log).", true);
    }
}

// What goes wrong without "Reduce flicker in games near 60 fps", with this display's numbers
// where they are known.
std::wstring LfcProblemText() {
    core::DoublingPoint own = OwnDoubling();
    if (!FloorChoices() || !PanelDisplay().ownMinHz || !own.starts)
        return L"Your display can refresh far more slowly than 60 Hz, but the NVIDIA driver already starts showing every frame "
               L"twice (frame doubling) when a game drops a little below 60 fps. A game running around there makes the screen keep "
               L"jumping between about 55 Hz and 110 Hz, and OLED and VA panels show every jump as a change in brightness.";
    std::wstring text = L"Your " + std::to_wstring(PanelDisplay().modeHz) + L" Hz display can refresh as slowly as " +
                        std::to_wstring(PanelDisplay().ownMinHz) + L" Hz, but the NVIDIA driver already starts showing every frame twice "
                        L"(frame doubling) when a game drops below " + Fps(own.starts) + L" fps";
    if (Fps(own.stops) != Fps(own.starts)) text += L", and only stops again above " + Fps(own.stops) + L" fps";
    return text + L". A game running around there makes the screen keep jumping between about " + Fps(own.starts) + L" Hz and " +
           Fps(own.starts * 2) + L" Hz, and OLED and VA panels show every jump as a change in brightness.";
}

// "48 fps", or words when the display's minimum is not known.
std::wstring LfcMinimumText() {
    return FloorChoices() && PanelDisplay().ownMinHz ? std::to_wstring(PanelDisplay().ownMinHz) + L" fps" : L"the display's own lowest refresh rate";
}

// The short version, for the switch in the panel.
void LfcPanelText(std::wstring* text, std::wstring* detail) {
    core::DoublingPoint own = OwnDoubling();
    std::wstring minimum = LfcMinimumText();
    if (FloorChoices() && PanelDisplay().ownMinHz && own.starts)
        *text = L"For games that flicker at around " + OwnDoublingText() + L". Your display can go down to " +
                std::to_wstring(PanelDisplay().ownMinHz) + L" Hz, but the NVIDIA driver already starts doubling frames below " +
                Fps(own.starts) + L" fps, so near that point the screen keeps jumping between two refresh rates. This makes the "
                L"driver double frames only below " + minimum + L".";
    else
        *text = L"For games that flicker at around 50 to 60 fps. The NVIDIA driver starts doubling frames there, long before "
                L"the display's lowest refresh rate, so the screen keeps jumping between two refresh rates. This makes the driver "
                L"double frames only below " + minimum + L".";
    *detail = L"\x2022 Applies to all games, also while this app is closed\n"
              L"\x2022 Needs administrator rights; screens go black for a few seconds while the driver restarts\n"
              L"\x2022 A game that dips below " + minimum + L" can still flicker at that point";
}

// Asks one of the driver setting's questions. While it is open the tray icon still works,
// and must not open a second one (or start a second helper).
bool AskAboutLfc(const std::wstring& title, const std::wstring& body, const std::wstring& yesText, const std::wstring& noText,
                 bool warning = false) {
    g.lfcAsking = true;
    bool yes = AskYesNo(title, body, yesText, noText, warning);
    g.lfcAsking = false;
    return yes;
}

// The switch in the panel: explains what will happen, and asks.
void OnLfcCommand() {
    if (g.lfcAsking) return;   // its question is open already
    if (g.lfcBusy) { Notify(L"The driver setting is still being changed. This takes a few seconds."); return; }
    g.lfc = lfc::Read();
    if (!g.lfc.adapters) { Notify(L"No NVIDIA graphics card was found, so there is no driver setting to change.", true); return; }
    std::wstring range = OwnDoublingText();
    std::wstring minimum = LfcMinimumText();
    if (LfcActive()) {
        if (!AskAboutLfc(L"Go back to the NVIDIA driver's own frame doubling?",
                      L"Games running at " + range + L" can flicker again.\n\n"
                      L"Windows asks for administrator permission, and all screens go black for a few seconds while the "
                      L"graphics driver restarts. Close running games and videos first.",
                      L"Undo the setting", L"Keep it", true)) return;
        RunLfcHelper(false);
        return;
    }
    if (!AskAboutLfc(L"Reduce flicker in games near 60 fps?",
                  L"## What it does\n\n" + LfcProblemText() + L"\n\n"
                  L"This changes a hidden setting of the graphics driver (vrrFrameSplitBehavior) so that it doubles frames only below " +
                  minimum + L", where the display really needs it. Between " + minimum + L" and 60 fps the refresh rate then simply "
                  L"follows the game, without jumps.\n\n"
                  L"## When to use it\n\n"
                  L"When a game flickers while it runs at around " + range + L", for example a game capped at 60 fps that dips "
                  L"below that now and then. Games that stay well above 60 fps do not need it. For flicker in desktop programs, use the program list instead.\n\n"
                  L"## Trade-offs\n\n"
                  L"\x2022 It applies to all games and programs, also while this app is closed.\n"
                  L"\x2022 Windows asks for administrator permission, and the graphics driver restarts: all screens go black for a few "
                  L"seconds. Close running games and videos first.\n"
                  L"\x2022 A game that dips below " + minimum + L" still gets frame doubling there, and can flicker at that point.\n"
                  L"\x2022 NVIDIA does not document this setting; it comes from public analysis of the driver. A driver update can "
                  L"reset it, and the app tells you when that happens.\n"
                  L"\x2022 You can undo it here at any time.",
                  L"Change the setting", L"Not now", true)) return;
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
    if (!g.floorHold.Engaged()) NvidiaRelease();   // what the driver restart may have kept from being given back
    SurveyDisplays();
    UpdateState();
    std::wstring minimum = FloorChoices() && PanelDisplay().ownMinHz ? std::to_wstring(PanelDisplay().ownMinHz) + L" fps" : L"the display's own minimum";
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
        Notify(done + L" You can undo it in the control panel.", reboot);
        return;
    }
    std::wstring names;
    for (const std::wstring& exe : floored) {
        const core::App* app = g.config.FindApp(exe);
        names += L"\n\x2022 " + exe + L" (" + FloorShortText(app->floor) + L")";
    }
    if (!AskAboutLfc(L"Take games with a floor off the list?",
                  done + L"\n\n"
                  L"These programs on your list keep the refresh rate above a floor while they have focus:" + names + L"\n\n"
                  L"Below its floor the driver has to double frames again, so for these programs the switching comes back at the floor's "
                  L"rate instead of " + minimum + L".\n\nYou can add a game back if it still flickers, for example on loading screens.",
                  L"Take them off", L"Keep them"))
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

// ---------------------------------------------------------------- control panel

// The panel's rows for one listed program. Expanded, they include its choices and the way
// off the list. `block` is its place in g.menuPrograms.
void AddProgramRows(std::vector<ui::Item>& items, size_t block, const core::App& app) {
    UINT base = ID_PROGRAM_BASE + (UINT)block * kProgramIdBlock;
    bool expanded = app.exe == g.expandedProgram;
    ui::Item row;
    row.kind = ui::Kind::Program;
    row.id = base + kProgramExpand;
    row.title = app.exe;
    bool nothingToActOn = !g.amdPresent && !NvidiaDisplayProblem().empty();
    if (!g.nvidiaPresent && !g.amdPresent) row.text = L"Not fixed: nothing on this PC can fix it";
    else if (!NvidiaFixOn() && !AmdFixOn()) row.text = L"Not fixed: the fix is switched off";
    else if (nothingToActOn) row.text = L"Not fixed: no G-SYNC display to act on";
    else if (FloorChoices()) row.text = Capitalized(FloorShortText(app.floor));
    else row.text = L"Flicker reduced while it is in front";
    if (app.exe == g.lastProgram) {
        row.badge = L"Just used";
        row.tone = ui::Tone::Good;
    }
    row.on = expanded;
    items.push_back(row);
    if (!expanded) return;

    if (FloorChoices()) {
        ui::Item caption;
        caption.kind = ui::Kind::Caption;
        caption.sub = true;
        caption.text = L"While it is in front, your " + std::to_wstring(PanelDisplay().modeHz) + L" Hz display";
        if (PanelDisplay().ownMinHz) caption.text += L" (lowest " + std::to_wstring(PanelDisplay().ownMinHz) + L" Hz)";
        caption.text += L" runs:";
        if (g.vrrDisplays > 1) caption.text += L" (The floor goes on the display the program is on; another display gets the same share of its own rate.)";
        items.push_back(caption);
        auto choice = [&](const core::Floor& floor, UINT id, bool chosen) {
            ui::Item item;
            item.kind = ui::Kind::Choice;
            item.sub = true;
            item.id = id;
            item.on = chosen;
            FloorChoiceText(floor, &item.title, &item.text);
            items.push_back(item);
        };
        for (core::FloorMode mode : { core::FloorMode::Steady, core::FloorMode::Game, core::FloorMode::Strong }) {
            bool chosen = app.floor.mode == mode;
            if (!chosen && mode != core::FloorMode::Steady && !FloorUseful(mode)) continue;   // would change nothing on this display
            choice({ mode, 0 }, base + (UINT)mode, chosen);
        }
        if (app.floor.mode == core::FloorMode::Custom) choice(app.floor, 0, true);
    }
    ui::Item remove;
    remove.kind = ui::Kind::Action;
    remove.sub = true;
    remove.id = base + kProgramRemove;
    remove.action = L"Remove from list";
    remove.tone = ui::Tone::Warn;
    items.push_back(remove);
}

ui::Panel BuildPanel() {
    ui::Panel panel;
    panel.title = kAppName;
    const auto& apps = g.config.apps;
    std::wstring count = std::to_wstring(apps.size()) + (apps.size() == 1 ? L" program" : L" programs");
    if (!g.nvidiaPresent && !g.amdPresent) {
        panel.status = Capitalized(NoFix().brief);
        panel.statusTone = ui::Tone::Warn;
    } else if (g.lfcBusy) {
        panel.status = L"Changing the driver setting\x2026";
        panel.statusTone = ui::Tone::Muted;
    } else if (!NvidiaFixOn() && !AmdFixOn()) {
        panel.status = L"Off: switch on a fix below to use it";
        panel.statusTone = ui::Tone::Warn;
    } else if (!g.amdPresent && !NvidiaDisplayProblem().empty()) {
        panel.status = g.nvidiaDisplays ? L"On, but G-SYNC is off on every display" : L"On, but no display is on the NVIDIA card";
        panel.statusTone = ui::Tone::Warn;
    } else {
        panel.status = L"On, watching " + count;
        panel.statusTone = ui::Tone::Good;
    }
    std::vector<ui::Item>& items = panel.items;
    auto add = [&](ui::Kind kind, const std::wstring& title, const std::wstring& text = L"", UINT id = 0) -> ui::Item& {
        ui::Item item;
        item.kind = kind;
        item.title = title;
        item.text = text;
        item.id = id;
        items.push_back(item);
        return items.back();
    };
    std::wstring hotkeyTip = g.hotkeyOk ? L"Tip: press " + HotkeyText() + L" in any program to add it or take it off the list." : L"";
    if (g.config.hotkey.key && !g.hotkeyOk)
        add(ui::Kind::Note, L"", L"The hotkey " + HotkeyText() + L" is taken by another program. Change it in settings.ini.").tone = ui::Tone::Warn;
    // what stands in the way, with what to do about it
    std::vector<std::wstring> problems;
    if (!g.nvidiaPresent && !g.amdPresent) problems.push_back(NoFix().advice);
    else {
        if (!NvidiaMissing().advice.empty()) problems.push_back(NvidiaMissing().advice);
        if (!AmdMissing().advice.empty()) problems.push_back(AmdMissing().advice);
        if (!NvidiaDisplayProblem().empty() && !g.amdPresent) problems.push_back(NvidiaDisplayProblem());
    }
    for (const std::wstring& problem : problems) add(ui::Kind::Note, L"", problem).tone = ui::Tone::Warn;

    // the program the user was just in, when it is not listed yet: one click to add it
    const core::App* last = g.config.FindApp(g.lastProgram);
    if (!g.lastProgram.empty() && !last) {
        add(ui::Kind::Section, L"Just used");
        ui::Item& hero = add(ui::Kind::Hero, g.lastProgram,
                             L"Not on your list, so nothing is done about its flicker yet." +
                                 std::wstring(g.lastProgramFullscreen && FloorChoices()
                                                  ? L" It ran fullscreen, so it is added as a game and keeps VRR."
                                                  : L""),
                             ID_TOGGLE_PROGRAM);
        hero.action = L"Add to list";
        hero.detail = hotkeyTip;
    }

    add(ui::Kind::Section, L"Programs on your list (" + std::to_wstring(apps.size()) + L")");
    g.menuPrograms.clear();
    for (const core::App& app : apps) g.menuPrograms.push_back(app.exe);
    if (apps.empty()) {
        add(ui::Kind::Note, L"", L"Nothing on the list yet. Click into a program that flickers, then open this panel again to add it.");
    } else {
        if (last) AddProgramRows(items, (size_t)(last - apps.data()), *last);   // the one just used comes first
        for (size_t i = 0; i < apps.size(); i++)
            if (&apps[i] != last) AddProgramRows(items, i, apps[i]);
    }
    if (g.lastProgram.empty() && !apps.empty())
        add(ui::Kind::Note, L"", L"To add a program, click into it, then open this panel again: it shows up at the top with a button "
                                 L"to add it.");
    if (last || g.lastProgram.empty()) {
        if (!hotkeyTip.empty()) add(ui::Kind::Note, L"", hotkeyTip);
    }

    // one switch per graphics driver found; the vendor is only named when there are two
    if (g.nvidiaPresent || g.amdPresent || g.lfc.adapters) add(ui::Kind::Section, L"Flicker fixes");
    bool both = g.nvidiaPresent && g.amdPresent;
    if (g.nvidiaPresent) {
        ui::Item& item = add(ui::Kind::Toggle, both ? L"NVIDIA: reduce flicker for listed programs" : L"Reduce flicker for listed programs",
                             L"While a listed program is in front, the refresh rate is held up, so the screen dims and brightens far less. "
                             L"G-SYNC stays on and the screen never goes black.",
                             ID_NVIDIA_FIX);
        item.on = g.config.nvidiaFloor;
        item.enabled = !g.lfcBusy;
    }
    if (g.amdPresent) {
        ui::Item& item = add(ui::Kind::Toggle, both ? L"AMD: reduce flicker for listed programs" : L"Reduce flicker for listed programs",
                             L"While a listed program is in front, FreeSync is switched off, and back on a few seconds after. "
                             L"The screen may go black for a moment at each switch.",
                             ID_AMD_FIX);
        item.on = g.config.amdFix;
        item.badge = L"Experimental";
    }
    if (g.lfc.adapters) {
        ui::Item& item = add(ui::Kind::Toggle, L"Reduce flicker in games near 60 fps", L"", ID_LFC_FIX);
        LfcPanelText(&item.text, &item.detail);
        item.on = LfcActive();
        item.badge = L"Experimental";
        if (g.lfcBusy) {
            item.badge = L"Changing\x2026";
            item.tone = ui::Tone::Muted;
            item.enabled = false;
        } else if (g.lfcAsking) {
            item.enabled = false;   // its question is open
        } else if (g.config.lfcFix && !LfcActive()) {
            item.badge = L"Reset by a driver update";
            item.tone = ui::Tone::Warn;
        }
    }

    add(ui::Kind::Section, L"General");
    add(ui::Kind::Toggle, L"Start with Windows", L"Starts quietly in the tray when you sign in.", ID_AUTOSTART).on = AutostartEnabled();

    add(ui::Kind::Link, L"Edit list as text", L"", ID_EDIT_LIST);
    add(ui::Kind::Link, L"Open log", L"", ID_OPEN_LOG);
    add(ui::Kind::Link, L"Quit", L"", ID_EXIT);
    return panel;
}

void RefreshPanel() {
    if (ui::PanelOpen()) ui::RefreshPanel(BuildPanel());
}

// Without Direct2D (never on Windows 10 and 11, but just in case): a plain menu with the
// way to the log and out.
void ShowFallbackMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_EDIT_LIST, L"Edit program list...");
    AppendMenuW(menu, MF_STRING, ID_OPEN_LOG, L"Open log");
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"Exit");
    POINT cursor;
    GetCursorPos(&cursor);
    SetForegroundWindow(g.window);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, g.window, nullptr);
    PostMessageW(g.window, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void ShowPanel() {
    g.config.ReloadAppsIfChanged();
    // G-SYNC may have been switched on in the meantime, which no message announces
    if (g.nvidiaPresent && !g.vrrDisplays) SurveyDisplays();
    GuessLastProgram();
    // the program the user was just in opens with its choices showing
    g.expandedProgram = g.config.FindApp(g.lastProgram) ? g.lastProgram : L"";
    NOTIFYICONIDENTIFIER icon = { sizeof icon, g.window, 1, {} };
    RECT rect = {};
    if (FAILED(Shell_NotifyIconGetRect(&icon, &rect))) rect = {};
    if (!ui::OpenPanel(g.window, g.instance, BuildPanel(), rect)) ShowFallbackMenu();
}

// A click on a program's row or one of its choices. The program is looked up by name: the
// list may have changed since the panel was built.
void OnProgramCommand(UINT id) {
    size_t block = (id - ID_PROGRAM_BASE) / kProgramIdBlock;
    UINT action = (id - ID_PROGRAM_BASE) % kProgramIdBlock;
    if (block >= g.menuPrograms.size()) return;
    const std::wstring& exe = g.menuPrograms[block];
    if (!g.config.FindApp(exe)) return;
    if (action == kProgramExpand) g.expandedProgram = g.expandedProgram == exe ? L"" : exe;
    else if (action == kProgramRemove) ToggleProgram(exe, false);
    else if (action <= (UINT)core::FloorMode::Strong) SetProgramFloor(exe, (core::FloorMode)action);
}

void OnCommand(UINT id) {
    if (id >= ID_PROGRAM_BASE) { OnProgramCommand(id); return; }
    switch (id) {
    case ID_TOGGLE_PROGRAM:
        ToggleProgram(g.lastProgram, g.lastProgramFullscreen);
        if (g.config.FindApp(g.lastProgram)) g.expandedProgram = g.lastProgram;
        break;
    case ID_EDIT_LIST: ui::ClosePanel(); OpenInNotepad(g.config.appsPath); break;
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
    case ID_OPEN_LOG: ui::ClosePanel(); OpenInNotepad(g.config.logPath); break;
    case ID_EXIT: ui::ClosePanel(); DestroyWindow(g.window); break;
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
        // a click on the icon opens the panel, and closes it when it is open
        if (LOWORD(lParam) == WM_RBUTTONUP || LOWORD(lParam) == WM_LBUTTONUP) {
            if (ui::PanelOpen()) ui::ClosePanel();
            else if (!ui::PanelJustClosed()) ShowPanel();
        }
        if (LOWORD(lParam) == NIN_BALLOONUSERCLICK && g.balloonReapplies) {
            g.balloonReapplies = false;
            OnLfcCommand();
        }
        return 0;
    case WM_SHOW_PANEL:
        Log(L"started again: opening the control panel");
        if (!ui::PanelOpen()) ShowPanel();
        return 0;
    case WM_COMMAND:
        OnCommand(LOWORD(wParam));
        RefreshPanel();
        return 0;
    case WM_HOTKEY:
        ReadFocus();
        ToggleProgram(g.focusedExe, LooksLikeGame(g.focusedWindow), true);
        RefreshPanel();
        return 0;
    case WM_KEYDOWN:   // the test helper's keys, for the panel
        ui::PanelKey((UINT)wParam);
        return 0;
    case WM_TIMER:
        OnTimer(wParam);
        return 0;
    case WM_FOCUS_EVENT:
        // While focus moves, Windows can briefly report no or the previous window, so the
        // focus is read again shortly after (kSettleStepsMs).
        g.focusEventAt = GetTickCount64();
        UpdateState();
        return 0;
    case WM_DISPLAYCHANGE:   // also what a driver installed, updated or restarted looks like
        OnDisplaysChanged();
        RefreshPanel();
        return 0;
    case WM_POWERBROADCAST:
        // Waking up can reset the driver's adaptive sync state without a display change.
        if (wParam == PBT_APMRESUMEAUTOMATIC) {
            Log(L"resumed from sleep");
            OnDisplaysChanged();
            RefreshPanel();
        }
        return TRUE;
    case WM_ENDSESSION:
        if (wParam) ReleaseEverything();   // shutdown or sign-out
        return 0;
    case WM_DESTROY:
        ReleaseEverything();
        nvidia::Shutdown();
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
    std::wstring text = L"It lives in the system tray, next to the clock. Click its icon to open the control panel.\n\n## How to use it\n\n";
    if (g.hotkeyOk)
        text += L"\x2022 Click into a program or game that flickers and press " + HotkeyText() + L" to add it to your list. "
                L"Press it again to take it off. A few common programs are on the list already.\n";
    else
        text += L"\x2022 Click into a program or game that flickers, then open the control panel and add it to your list.\n";
    if (g.nvidiaPresent)
        text += L"\x2022 NVIDIA card found: while a listed program is in front, its refresh rate is held steady. "
                L"G-SYNC stays on and the screen never goes black.\n"
                L"\x2022 Games keep VRR: a program you add while it runs fullscreen counts as a game, and its refresh rate only gets a "
                L"floor, low enough for VRR and high enough to flicker much less. The control panel lets you change this per program.\n";
    if (g.amdPresent)
        text += L"\x2022 AMD card found: to use the fix, open the control panel and switch on \"Reduce flicker for listed programs\". "
                L"FreeSync is then off while a listed program is in front, and the screen may go black briefly at each switch.\n";
    if (!g.nvidiaPresent && !g.amdPresent) text += L"\x2022 " + NoFix().advice + L"\n";
    else if (!NvidiaDisplayProblem().empty() && !g.amdPresent) text += L"\x2022 " + NvidiaDisplayProblem() + L"\n";
    if (!text.empty() && text.back() == L'\n') text.pop_back();
    ShowDialog(L"VRR De-Flickerer " VRR_VERSION_W L" is running", text);
}

// Finds the drivers and puts right whatever an earlier run left behind.
void StartFixes() {
    Log(L"VRR De-Flickerer " VRR_VERSION_W L" on Windows %ls", WindowsVersion().c_str());
    ProbeDrivers(true);
    if (g.nvidiaPresent && !g.config.nvidiaFloorDisplays.empty()) {
        Log(L"nvidia: a previous run ended while holding the refresh floor; taking it off");
        NvidiaRelease();
    }
    SurveyDisplays();
    if (!g.config.amdOffDisplays.empty() && g.amdPresent) {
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
        // started again, probably because the tray icon was not found: show the running one's panel
        HWND running = FindWindowW(kWindowClass, nullptr);
        if (running) {
            DWORD pid = 0;
            GetWindowThreadProcessId(running, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(running, WM_SHOW_PANEL, 0, 0);
            return 0;
        }
        ShowDialog(L"VRR De-Flickerer is already running", L"Look for its icon in the system tray, next to the clock, and click it to open the control panel.");
        return 0;
    }
    g.config.LoadSettings();
    if (!g.config.hotkeyInFile) g.config.SaveSettings();   // so the hotkey can be found and changed there
    RefreshAutostart();   // the exe may have been moved since "Start with Windows" was ticked
    if (!CreateTrayWindow()) {
        Log(L"the app's window could not be created (error %lu)", GetLastError());
        return 1;
    }
    StartFixes();
    g.config.LoadApps();   // after the displays are known: a new list explains their range at the top
    Log(L"started: %d programs, nvidia %d (refresh floor %ls), amd %d (FreeSync switch %ls)", (int)g.config.apps.size(),
        g.nvidiaPresent, g.config.nvidiaFloor ? L"on" : L"off", g.amdPresent, g.config.amdFix ? L"on" : L"off");
    // edits to apps.txt are announced; without that (some network folders) the safety timer looks
    g.appsWatch = FindFirstChangeNotificationW(g.config.dirPath.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);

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

    // Waits for window messages, the driver setting's helper and edits to apps.txt at once.
    for (bool quit = false; !quit;) {
        HANDLE handles[2];
        DWORD count = 0;
        if (g.lfcProcess) handles[count++] = g.lfcProcess;
        if (g.appsWatch != INVALID_HANDLE_VALUE) handles[count++] = g.appsWatch;
        DWORD woke = MsgWaitForMultipleObjectsEx(count, handles, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (woke < WAIT_OBJECT_0 + count) {
            HANDLE signalled = handles[woke - WAIT_OBJECT_0];
            if (signalled == g.lfcProcess) {
                g.lfcProcess = nullptr;
                OnLfcDone(lfc::HelperResult(signalled));
                RefreshPanel();
            } else {
                OnAppsFolderChanged();
            }
            continue;
        }
        if (woke == WAIT_FAILED && g.appsWatch != INVALID_HANDLE_VALUE) {   // never spin: drop the folder watch
            FindCloseChangeNotification(g.appsWatch);
            g.appsWatch = INVALID_HANDLE_VALUE;
        }
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) { quit = true; break; }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }

    if (g.appsWatch != INVALID_HANDLE_VALUE) FindCloseChangeNotification(g.appsWatch);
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

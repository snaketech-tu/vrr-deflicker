// NVIDIA, second fix: when frame doubling starts (core.h, "frame doubling").
//
// The NVIDIA driver starts showing every frame twice well above the display's lowest VRR
// rate, so a game running at 50 to 60 fps keeps jumping between 1x and 2x the rate, which
// shows as flicker on OLED panels. The hidden driver setting vrrFrameSplitBehavior moves that
// point down to the display's own minimum.
//
// Unlike the refresh floor this is a registry value of the graphics adapter: it covers every
// program, stays when the app is closed, needs administrator rights to change, and the driver
// only reads it when it starts, so the adapter is restarted (all screens go black for a few
// seconds). The app does the elevated part by starting itself again with administrator
// rights and the arguments below (HelperMain).
#pragma once
#include <windows.h>
#include <cstdint>
#include <string>

namespace lfc {

// What the NVIDIA adapters in the PC have now. Reading needs no administrator rights.
struct State {
    int adapters = 0;            // NVIDIA display adapters present
    int fixed = 0;               // of those, how many have the fix (core::FrameSplitFixed)
    bool valuePresent = false;   // the first adapter has the value at all (absent = the driver's own)
    uint32_t value = 0;          // and what it is
    std::wstring driverVersion;  // of the first adapter, e.g. 32.0.15.9186
};
State Read();

// The helper: the same exe, started with administrator rights and one of these command
// lines. It writes (or deletes) the value on every NVIDIA adapter, restarts them and exits
// with a Result. Command lines: --lfc-set <hex value>   or   --lfc-delete
bool IsHelperCommand(const wchar_t* commandLine);
int HelperMain(const wchar_t* commandLine);

// The helper's exit codes.
enum Result {
    kDone = 0,              // written, and the driver restarted with it
    kNeedsReboot = 1,       // written, but the driver could not be restarted: takes effect after a restart of Windows
    kWriteFailed = 2,       // could not be written
    kNoAdapter = 3,         // no NVIDIA display adapter found
    kCancelled = 100,       // not the helper's: the user said no to the administrator prompt
    kNotStarted = 101,      // not the helper's: it could not be started
};

// Starts the helper with administrator rights (Windows asks the user) and returns its
// process, which is signalled when it is done; HelperResult then reads the Result and closes
// it. Null if it did not start; then *result says why (kCancelled or kNotStarted).
HANDLE StartHelper(HWND window, const std::wstring& arguments, int* result);
int HelperResult(HANDLE process);

// Command lines for StartHelper.
std::wstring SetArguments(uint32_t value);
std::wstring DeleteArguments();

}  // namespace lfc

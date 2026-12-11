// NVIDIA fix: the refresh floor. G-SYNC stays on, but the driver may wait at most about one
// refresh period between two refreshes, so the panel refreshes at a constant rate however
// unevenly the focused program draws. This is the driver's "maximum frame interval"
// (NvAPI_DISP_SetAdaptiveSyncData), the same limit the panel's own minimum refresh rate
// normally sets. It takes effect at once, for the whole display, and is not a mode change,
// so the screen does not blank.
//
// Display ids are the driver's own. The `error` results are NvAPI_Status codes for the log.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core.h"

namespace nvidia {

// Whether the NVIDIA driver can hold the floor. Asks the driver each time it is not loaded
// (called at start, when the displays change and when a retry is due, so a driver installed,
// updated or restarted while the app runs is picked up). The driver library stays loaded
// after a Ready answer, for the calls that follow, until UnloadIfIdle.
enum class Status {
    Ready,          // installed, answers, and has the per-display adaptive sync functions
    NoDriver,       // nvapi64.dll is not there: no NVIDIA card, or its driver is not installed
    TooOld,         // the driver predates the per-display adaptive sync functions
    NotAnswering,   // the library is there but did not start (at logon, during a driver restart): worth asking again
};
Status Probe();

// Unloads the driver library once nothing has used it for `idleMs` and no floor is held, so
// a quick Alt+Tab trip does not load and start the driver again, and the app holds nothing
// of the driver while it is idle for longer.
void UnloadIfIdle(uint64_t idleMs);

// Puts the floor on the display named `device` (as Windows names it, e.g. \\.\DISPLAY1; ""
// for every display) if it is in G-SYNC mode, and appends its id to `ids`. A display in `ids`
// that is not `device` gets its own range back (and leaves `ids` if it did): the floor follows
// the focused program from monitor to monitor. `floor` says how far the display's refresh
// rate may drop (core::FloorHz). Called again while the floor is held, it changes the floor.
// Returns how many displays hold it now, or -1 if the driver cannot be reached. *error gets
// the first failing status (0 if none).
// `own` collects, per display id, the longest time between two refreshes (microseconds)
// the display had before the floor: FloorOff needs it to put the display's range back.
int FloorOn(const core::Floor& floor, const std::wstring& device, std::vector<uint64_t>* ids, core::Pairs* own, int* error);

// Checks that the displays holding the floor still hold it and puts it back where the driver
// dropped it or the display changed mode. A display that keeps refusing is no longer
// watched (it stays owed). Returns how many had to be put back.
int FloorKeep(const core::Floor& floor, const core::Pairs& own);

// Takes the floor off the displays in `owed`, back to each display's own range as noted in
// `own`. (The driver's documented "0 = the display's default" leaves a floor in place, so
// the range has to be written back explicitly.) On return `owed` holds the displays still
// owed: not connected or not in G-SYNC mode right now, or the driver refused. A noted range
// the driver no longer accepts is replaced in `own` by the longest it does accept. Returns the number restored, or -1 if
// the driver cannot be reached.
int FloorOff(std::vector<uint64_t>* owed, core::Pairs* own, int* error);

// A display an NVIDIA card drives, as far as the control panel and the explanations need it.
struct DisplayInfo {
    uint32_t id;
    std::wstring device; // Windows' name for it, e.g. \\.\DISPLAY1
    unsigned modeHz;     // refresh rate of its mode; 60 is assumed where Windows does not say
    unsigned ownMinHz;   // the lowest rate it goes down to by itself, 0 if not known
    bool vrr;            // G-SYNC is switched on for it
};

// Writes what the driver says about each display's VRR state to the log and returns the
// displays. Notes each display's own interval in `own`, like FloorOn; `owed` are the
// displays that may still hold a floor of ours.
std::vector<DisplayInfo> Survey(core::Pairs* own, const std::vector<uint64_t>& owed);

// At exit: unloads the driver library unless a floor is still held.
void Shutdown();

}  // namespace nvidia

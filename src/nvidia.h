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
#include <vector>

#include "core.h"

namespace nvidia {

// Whether the NVIDIA driver can hold the floor. Asks the driver each time (it is called at
// start and when the displays change, so a driver installed or updated while the app runs
// is picked up).
enum class Status {
    Ready,          // installed, answers, and has the per-display adaptive sync functions
    NoDriver,       // nvapi64.dll is not there: no NVIDIA card, or its driver is not installed
    TooOld,         // the driver predates the per-display adaptive sync functions
    NotAnswering,   // the library is there but did not start (NvAPI_Initialize failed)
};
Status Probe();

// Puts the floor on every display that is in G-SYNC mode and appends those displays' ids to
// `ids`. `floor` says how far each display's refresh rate may drop (core::FloorHz). Called
// again while the floor is held, it changes the floor. Returns how many displays hold it
// now, or -1 if the driver cannot be reached. *error gets the first failing status (0 if
// none).
// `own` collects, per display id, the longest time between two refreshes (microseconds)
// the display had before the floor: FloorOff needs it to put the display's range back.
int FloorOn(const core::Floor& floor, std::vector<uint64_t>* ids, core::Pairs* own, int* error);

// Checks that the displays holding the floor still hold it and puts it back where the driver
// dropped it or the display changed mode. Returns how many had to be put back.
int FloorKeep(const core::Floor& floor, const core::Pairs& own);

// Takes the floor off the displays in `owed`, back to each display's own range as noted in
// `own`. (The driver's documented "0 = the display's default" leaves a floor in place, so
// the range has to be written back explicitly.) On return `owed` holds the displays still
// owed: not connected or not in G-SYNC mode right now, or the driver refused. Returns the
// number restored, or -1 if the driver cannot be reached.
int FloorOff(std::vector<uint64_t>* owed, const core::Pairs& own, int* error);

// A display an NVIDIA card drives, as far as the menu and the explanations need it.
struct DisplayInfo {
    uint32_t id;
    unsigned modeHz;     // refresh rate of its mode; 60 is assumed where Windows does not say
    unsigned ownMinHz;   // the lowest rate it goes down to by itself, 0 if not known
    bool vrr;            // G-SYNC is switched on for it
};

// Writes what the driver says about each display's VRR state to the log and returns the
// displays. Notes each display's own interval in `own`, like FloorOn.
std::vector<DisplayInfo> Survey(core::Pairs* own);

}  // namespace nvidia

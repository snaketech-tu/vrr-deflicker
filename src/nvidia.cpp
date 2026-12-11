#include "nvidia.h"
#include "nvidia_abi.h"
#include "util.h"
#include <windows.h>
#include <algorithm>
#include <string>
#include <type_traits>

namespace nvidia {
namespace {

struct Api {
    int (__cdecl *Initialize)();
    int (__cdecl *Unload)();
    int (__cdecl *GetDisplayIdByDisplayName)(const char* name, uint32_t* id);
    int (__cdecl *GetAdaptiveSyncData)(uint32_t display, NvGetAdaptiveSyncData* data);
    int (__cdecl *SetAdaptiveSyncData)(uint32_t display, NvSetAdaptiveSyncData* data);
    int (__cdecl *GetVrrInfo)(uint32_t display, NvGetVrrInfo* info);   // null on older drivers
};

// nvapi64.dll, loaded and started for as long as this object lives.
class Driver {
public:
    Driver() {
        // System32 only: never pick up a DLL from beside the exe
        dll_ = LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll_) { status_ = Status::NoDriver; return; }
        status_ = Status::NotAnswering;
        typedef void* (__cdecl *QueryInterfaceFn)(uint32_t id);
        auto query = (QueryInterfaceFn)(void*)GetProcAddress(dll_, "nvapi_QueryInterface");
        if (!query) return;
        auto bind = [&](auto& fn, uint32_t id) {
            fn = (std::remove_reference_t<decltype(fn)>)query(id);
            return fn != nullptr;
        };
        if (!bind(api_.Initialize, NVID_Initialize) || !bind(api_.Unload, NVID_Unload)) return;
        bool displayControl = bind(api_.GetDisplayIdByDisplayName, NVID_DISP_GetDisplayIdByDisplayName);
        displayControl = bind(api_.GetAdaptiveSyncData, NVID_DISP_GetAdaptiveSyncData) && displayControl;
        displayControl = bind(api_.SetAdaptiveSyncData, NVID_DISP_SetAdaptiveSyncData) && displayControl;
        bind(api_.GetVrrInfo, NVID_Disp_GetVRRInfo);
        if (!displayControl) {
            Log(L"nvidia: this driver has no per-display adaptive sync control");
            status_ = Status::TooOld;
            return;
        }
        int status = api_.Initialize();
        if (status != NV_OK) { Log(L"nvidia: NvAPI_Initialize returned %d", status); return; }
        ready_ = true;
        status_ = Status::Ready;
    }
    ~Driver() {
        if (!dll_) return;
        // NvAPI_Unload has to be the last call into the library. If it says the library is
        // still busy, the DLL stays loaded rather than being pulled from under it.
        if (ready_) {
            int status = api_.Unload();
            if (status != NV_OK) { Log(L"nvidia: NvAPI_Unload returned %d, keeping the library loaded", status); return; }
        }
        FreeLibrary(dll_);
    }
    Driver(const Driver&) = delete;
    Driver& operator=(const Driver&) = delete;

    bool Ready() const { return ready_; }
    Status State() const { return status_; }
    const Api& Functions() const { return api_; }

private:
    HMODULE dll_ = nullptr;
    Api api_ = {};
    Status status_ = Status::NoDriver;
    bool ready_ = false;
};

// The driver library, shared by every call. It stays loaded while a floor is held (nothing
// documents whether the driver would otherwise quietly take it back) and for a while after
// its last use (UnloadIfIdle). A plain pointer, so that nothing is torn down behind the
// app's back when the process ends.
Driver* g_driver = nullptr;
uint64_t g_lastUse = 0;
Status g_lastStatus = Status::NoDriver;

// The started driver's functions, loading the library if needed; null if it does not answer.
const Api* Use() {
    if (!g_driver) g_driver = new Driver();
    g_lastUse = GetTickCount64();
    g_lastStatus = g_driver->State();
    if (g_driver->Ready()) return &g_driver->Functions();
    delete g_driver;
    g_driver = nullptr;
    return nullptr;
}

// ---------------------------------------------------------------- displays

struct Display { uint32_t id; std::wstring name; };

// The displays in use that an NVIDIA card drives.
std::vector<Display> Displays(const Api& api) {
    std::vector<Display> displays;
    for (DWORD index = 0;; index++) {
        DISPLAY_DEVICEW device = {};
        device.cb = sizeof(device);
        if (!EnumDisplayDevicesW(nullptr, index, &device, 0)) break;
        if (!(device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP)) continue;
        char name[64] = "";
        WideCharToMultiByte(CP_ACP, 0, device.DeviceName, -1, name, sizeof(name), nullptr, nullptr);
        uint32_t id = 0;
        if (api.GetDisplayIdByDisplayName(name, &id) != NV_OK) continue;   // driven by another card
        bool known = std::any_of(displays.begin(), displays.end(), [&](const Display& d) { return d.id == id; });
        if (!known) displays.push_back({ id, device.DeviceName });
    }
    return displays;
}

// The VRR flags of a display, read once per look at it.
struct VrrState {
    bool known = false;   // false: this driver cannot say
    uint32_t flags = 0;
    int status = 0;
};

VrrState ReadVrr(const Api& api, uint32_t display) {
    VrrState vrr;
    if (!api.GetVrrInfo) return vrr;
    NvGetVrrInfo info = {};
    info.version = NV_VRR_INFO_VERSION;
    vrr.status = api.GetVrrInfo(display, &info);
    vrr.flags = info.flags;
    vrr.known = vrr.status == NV_OK;
    return vrr;
}

// "VRR active 1, possible 1, requested 1, display in VRR mode 1", or why it is not known.
std::wstring VrrText(const VrrState& vrr) {
    if (!vrr.known)
        return vrr.status ? L"VRR state unknown (code " + std::to_wstring(vrr.status) + L")" : L"VRR state unknown (driver too old)";
    auto bit = [&](uint32_t mask) { return (vrr.flags & mask) ? L"1" : L"0"; };
    return std::wstring(L"VRR active ") + bit(NV_VRRINFO_ENABLED) + L", possible " + bit(NV_VRRINFO_POSSIBLE) + L", requested " +
           bit(NV_VRRINFO_REQUESTED) + L", display in VRR mode " + bit(NV_VRRINFO_DISPLAY_IN_VRR);
}

// Refresh rate of the display's current mode in Hz, 0 if unknown. 0 and 1 are what Windows
// reports for "the hardware default", which says nothing.
unsigned ModeHz(const std::wstring& name) {
    DEVMODEW mode = {};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(name.c_str(), ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1) return mode.dmDisplayFrequency;
    return 0;
}

// When the rate is unknown the floor assumes 60 Hz, the lowest rate in common use: that
// still keeps the panel off its slowest rates, and on a slower mode the driver turns the
// interval down and a longer one is tried.
const unsigned kAssumedHz = 60;

std::wstring ModeText(unsigned modeHz) {
    return modeHz ? std::to_wstring(modeHz) + L" Hz mode" : L"refresh rate unknown, " + std::to_wstring(kAssumedHz) + L" Hz assumed";
}

// What the driver reports about a display's adaptive sync.
struct SyncState {
    int status = 0;
    bool ok = false;
    NvGetAdaptiveSyncData data = {};
};

SyncState ReadSync(const Api& api, uint32_t display) {
    SyncState sync;
    sync.data.version = NV_GET_SYNC_VERSION;
    sync.status = api.GetAdaptiveSyncData(display, &sync.data);
    // "no data" only means nothing has been shown yet whose timing could be reported
    sync.ok = sync.status == NV_OK || sync.status == NV_DATA_NOT_FOUND;
    return sync;
}

// True if G-SYNC is switched on for the display. The VRR info says what the display is
// doing; older drivers only have the adaptive sync flag.
bool InVrrMode(const VrrState& vrr, const SyncState& sync) {
    if (vrr.known) return (vrr.flags & (NV_VRRINFO_DISPLAY_IN_VRR | NV_VRRINFO_POSSIBLE)) != 0;
    return sync.ok && !(sync.data.flags & NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC);
}

bool SameDevice(const std::wstring& a, const std::wstring& b) { return lstrcmpiW(a.c_str(), b.c_str()) == 0; }

uint32_t Micros(uint64_t ns) { return (uint32_t)((ns + 999) / 1000); }

// Sets the display's maximum frame interval and keeps G-SYNC on and frame splitting as it
// is. Never sets the "adaptive sync off" bit: that is a mode change, and the screen blanks.
int WriteInterval(const Api& api, uint32_t display, const SyncState& sync, uint64_t ns, int* revision) {
    NvSetAdaptiveSyncData wanted = {};
    wanted.version = NV_SET_SYNC_VERSION(2);
    wanted.maxFrameInterval = Micros(ns);
    wanted.maxFrameIntervalNs = ns;
    wanted.flags = sync.data.flags & NV_SYNC_FLAG_DISABLE_FRAME_SPLITTING;
    *revision = 2;
    int status = api.SetAdaptiveSyncData(display, &wanted);
    if (status == NV_INCOMPATIBLE_STRUCT_VERSION) {   // driver from before revision 2: microseconds only
        wanted.version = NV_SET_SYNC_VERSION(1);
        wanted.maxFrameIntervalNs = 0;
        *revision = 1;
        status = api.SetAdaptiveSyncData(display, &wanted);
    }
    return status;
}

// ---------------------------------------------------------------- refresh floor

// A display holding our floor.
struct Held {
    uint32_t id;
    std::wstring name;
    unsigned modeHz;     // the rate of the mode it was set for (0 = unknown)
    uint32_t expectUs;   // what the driver reads back while it holds; 0 = it does not report it
    int failures;        // FloorKeep's tries in a row that did not put it back
};
std::vector<Held> g_held;

// FloorKeep gives up on a display after this many tries in a row, rather than writing to
// the driver and the log every few seconds for as long as the program has focus.
const int kKeepTries = 3;

// Every interval this run has set as a floor, per display: a display reporting one of them
// may still hold it, so the report is not taken for the display's own.
std::vector<std::pair<uint32_t, uint32_t>> g_written;

std::vector<Held>::iterator FindHeld(uint32_t id) {
    return std::find_if(g_held.begin(), g_held.end(), [&](const Held& h) { return h.id == id; });
}

void Unwatch(uint32_t id) {
    auto held = FindHeld(id);
    if (held != g_held.end()) g_held.erase(held);
}

bool Near(uint32_t a, uint32_t b) { return a + 2 >= b && b + 2 >= a; }   // microseconds, allowing for rounding

bool WrittenHere(uint32_t id, uint32_t us) {
    return std::any_of(g_written.begin(), g_written.end(), [&](const auto& w) { return w.first == id && Near(w.second, us); });
}

// The display's own interval in microseconds as noted in `own`, 0 if it is not known.
uint32_t OwnInterval(const core::Pairs& own, uint32_t id) { return (uint32_t)core::PairValue(own, id); }

// The shortest floor this app sets on a mode of that rate: the steady one.
uint32_t SteadyUs(unsigned rate) { return Micros(core::FloorIntervalNs(rate, rate, core::kFloorSlack[0])); }

// Notes what the display reports as its own interval (core::NoteOwnInterval). `owed`: the
// display may still hold a floor of ours from before.
void NoteOwn(core::Pairs* own, uint32_t id, uint32_t reportedUs, unsigned rate, bool owed) {
    if (FindHeld(id) != g_held.end()) return;   // while it holds our floor, the driver reports the floor
    bool trusted = !owed && !WrittenHere(id, reportedUs);
    core::NoteOwnInterval(own, id, reportedUs, SteadyUs(rate), trusted);
}

unsigned OwnMinHz(uint32_t ownUs) { return ownUs ? (1000000 + ownUs / 2) / ownUs : 0; }

// Puts the floor on one display and notes it in g_held. `what` is added to its log lines.
// `own` is where the display's own interval is looked up and, if `note`, noted first (see
// FloorOn); `owed`: the display may still hold a floor of ours from before.
bool SetFloor(const Api& api, const Display& display, const core::Floor& floor, const wchar_t* what, core::Pairs* own, bool note,
              bool owed, int* status) {
    *status = 0;
    SyncState sync = ReadSync(api, display.id);
    if (!sync.ok) {
        *status = sync.status;
        Log(L"nvidia: refresh floor%ls on %ls (id %08X): the driver reports no adaptive sync data, code %d", what,
            display.name.c_str(), display.id, sync.status);
        return false;
    }
    VrrState vrr = ReadVrr(api, display.id);
    if (!InVrrMode(vrr, sync)) {
        Log(L"nvidia: refresh floor%ls on %ls (id %08X): not in G-SYNC mode, nothing to hold (%ls)", what, display.name.c_str(),
            display.id, VrrText(vrr).c_str());
        return false;
    }
    unsigned modeHz = ModeHz(display.name);
    unsigned rate = modeHz ? modeHz : kAssumedHz;
    if (note) NoteOwn(own, display.id, sync.data.maxFrameInterval, rate, owed);
    uint32_t ownUs = OwnInterval(*own, display.id);
    unsigned floorHz = core::FloorHz(floor, rate, OwnMinHz(ownUs));
    uint64_t tried = 0;
    for (double slack : core::kFloorSlack) {
        uint64_t ns = core::FloorIntervalNs(rate, floorHz, slack);
        if (ownUs) ns = std::min<uint64_t>(ns, (uint64_t)ownUs * 1000);   // never longer than the display's own
        if (ns == tried) break;   // a fixed floor the driver turned down; a second try would be the same
        tried = ns;
        int revision = 0;
        *status = WriteInterval(api, display.id, sync, ns, &revision);
        SyncState after = ReadSync(api, display.id);
        Log(L"nvidia: refresh floor%ls on %ls (id %08X, %ls): at most %u us between refreshes (%.1f Hz), revision %d: %ls, "
            L"code %d; the driver reads %u us (before: %u us); %ls",
            what, display.name.c_str(), display.id, ModeText(modeHz).c_str(), Micros(ns), core::IntervalHz(ns), revision,
            *status == NV_OK ? L"done" : L"refused", *status, after.data.maxFrameInterval, sync.data.maxFrameInterval,
            VrrText(vrr).c_str());
        if (*status == NV_OK) {
            if (!WrittenHere(display.id, Micros(ns))) g_written.emplace_back(display.id, Micros(ns));
            uint32_t reads = after.ok ? after.data.maxFrameInterval : 0;
            // Only a value the driver reports back can be watched for being dropped later.
            uint32_t expect = (Near(reads, Micros(ns)) || reads != sync.data.maxFrameInterval) ? reads : 0;
            auto held = FindHeld(display.id);
            if (held == g_held.end()) held = g_held.insert(g_held.end(), Held{});
            *held = { display.id, display.name, modeHz, expect, 0 };
            return true;
        }
        if (*status != NV_INVALID_ARGUMENT) break;   // only an interval too short for the driver is worth another try
    }
    return false;
}

// Takes the floor off one display. True if the driver accepted the display's own interval;
// false leaves the display owed. *status gets the failing status, if any.
bool ClearFloor(const Api& api, uint32_t id, bool connected, core::Pairs* own, int* status) {
    *status = 0;
    uint32_t ownUs = OwnInterval(*own, id);
    const wchar_t* outcome;
    bool done = false;
    uint32_t reads = 0;
    SyncState sync;
    if (!connected) {
        outcome = L"not connected right now, kept for later";
    } else if (!(sync = ReadSync(api, id)).ok) {
        *status = sync.status;
        outcome = L"the driver reports no adaptive sync data, kept for later";
    } else if (!InVrrMode(ReadVrr(api, id), sync)) {
        outcome = L"not in G-SYNC mode right now, kept for later";
    } else {
        // The display's own interval is written back explicitly. Asking for "the default"
        // (0) is all that is left when it is not known, and real drivers have been seen
        // to keep the floor then.
        int revision = 0;
        *status = WriteInterval(api, id, sync, (uint64_t)ownUs * 1000, &revision);
        uint32_t floorUs = sync.data.maxFrameInterval;
        if (*status == NV_INVALID_ARGUMENT && ownUs > floorUs + 2) {
            // Longer than the display allows now: its range was changed (with CRU, say) or
            // another monitor took this output, and the note is stale. "The default" would
            // leave the floor in place, so the driver is asked for the longest interval it
            // accepts, between the floor (accepted) and the note (refused).
            uint32_t accepts = floorUs, refuses = ownUs;
            bool found = false;
            for (int i = 0; i < 16 && refuses - accepts > 10; i++) {
                uint32_t middle = accepts + (refuses - accepts) / 2;
                int tried = WriteInterval(api, id, sync, (uint64_t)middle * 1000, &revision);
                if (tried == NV_OK) { accepts = middle; found = true; }
                else if (tried == NV_INVALID_ARGUMENT) refuses = middle;
                else break;
            }
            Log(L"nvidia: display id %08X no longer accepts its noted %u us between refreshes; %ls", id, ownUs,
                found ? (L"it accepts at most " + std::to_wstring(accepts) + L" us, noted instead").c_str() : L"nothing longer than the floor either");
            if (found) {
                core::ForgetPair(own, id);
                own->emplace_back(id, accepts);
                ownUs = accepts;
                *status = NV_OK;   // the last value it accepted is the one it has now
            }
        }
        done = *status == NV_OK;
        reads = ReadSync(api, id).data.maxFrameInterval;
        if (!done) outcome = L"refused, kept for later";
        else if (ownUs && Near(reads, ownUs)) outcome = L"done";
        else if (ownUs && Near(reads, sync.data.maxFrameInterval)) {
            done = false;   // still the floor: cleared later rather than forgotten now
            outcome = L"accepted, but the driver still reads the floor, kept for later";
        }
        else if (ownUs) outcome = L"accepted, but the driver reports another value";
        else if (reads == sync.data.maxFrameInterval) outcome = L"the display's own value is not known and the driver kept the floor";
        else outcome = L"done (the display's own value was not known, asked for the default)";
    }
    Log(L"nvidia: refresh floor off for display id %08X (back to its own %u us between refreshes): %ls, code %d; the driver reads %u us",
        id, ownUs, outcome, *status, reads);
    Unwatch(id);   // no longer watched; what is still owed is retried later
    return done;
}

bool Contains(const std::vector<uint64_t>& ids, uint32_t id) { return std::find(ids.begin(), ids.end(), (uint64_t)id) != ids.end(); }

void Remove(std::vector<uint64_t>* ids, uint32_t id) { ids->erase(std::remove(ids->begin(), ids->end(), (uint64_t)id), ids->end()); }

}  // namespace

Status Probe() { return Use() ? Status::Ready : g_lastStatus; }

void UnloadIfIdle(uint64_t idleMs) {
    if (!g_driver || !g_held.empty() || GetTickCount64() - g_lastUse < idleMs) return;
    delete g_driver;
    g_driver = nullptr;
}

void Shutdown() { UnloadIfIdle(0); }

int FloorOn(const core::Floor& floor, const std::wstring& device, std::vector<uint64_t>* ids, core::Pairs* own, int* error) {
    *error = 0;
    const Api* api = Use();
    if (!api) return -1;
    int held = 0;
    for (const Display& display : Displays(*api)) {
        int status = 0;
        if (!device.empty() && !SameDevice(display.name, device)) {
            // the focused program is on another monitor: this one gets its own range back
            if (Contains(*ids, display.id) && ClearFloor(*api, display.id, true, own, &status)) Remove(ids, display.id);
        } else if (SetFloor(*api, display, floor, L"", own, true, Contains(*ids, display.id), &status)) {
            if (!Contains(*ids, display.id)) ids->push_back(display.id);
            held++;
        }
        if (status != NV_OK && !*error) *error = status;
    }
    return held;
}

int FloorKeep(const core::Floor& floor, const core::Pairs& own) {
    if (!g_driver || g_held.empty()) return 0;
    const Api& api = g_driver->Functions();
    g_lastUse = GetTickCount64();
    core::Pairs ownCopy = own;   // SetFloor only reads it here
    int again = 0;
    for (const Held& held : std::vector<Held>(g_held)) {   // a copy: SetFloor rewrites g_held
        unsigned modeHz = ModeHz(held.name);
        if (modeHz != held.modeHz) {
            Log(L"nvidia: %ls changed mode (%ls before, now %ls)", held.name.c_str(), ModeText(held.modeHz).c_str(), ModeText(modeHz).c_str());
        } else {
            if (!held.expectUs) continue;   // the driver does not report the floor, so it cannot be checked
            SyncState sync = ReadSync(api, held.id);
            if (!sync.ok || Near(sync.data.maxFrameInterval, held.expectUs)) continue;
            Log(L"nvidia: %ls reads %u us between refreshes instead of %u us; the driver dropped the floor", held.name.c_str(),
                sync.data.maxFrameInterval, held.expectUs);
        }
        int status = 0;
        if (SetFloor(api, { held.id, held.name }, floor, L" set again", &ownCopy, false, true, &status)) {
            again++;
            continue;
        }
        auto still = FindHeld(held.id);
        if (still != g_held.end() && ++still->failures >= kKeepTries) {
            Log(L"nvidia: %ls did not take the floor back %d times in a row; no longer watched until the focus changes",
                held.name.c_str(), kKeepTries);
            g_held.erase(still);   // still owed: it gets its own range back with the others
        }
    }
    return again;
}

int FloorOff(std::vector<uint64_t>* owed, core::Pairs* own, int* error) {
    *error = 0;
    const Api* api = Use();
    if (!api) return -1;
    std::vector<Display> connected = Displays(*api);
    int restored = 0;
    std::vector<uint64_t> still;
    for (uint64_t id64 : *owed) {
        uint32_t id = (uint32_t)id64;
        bool isConnected = std::any_of(connected.begin(), connected.end(), [&](const Display& d) { return d.id == id; });
        int status = 0;
        if (ClearFloor(*api, id, isConnected, own, &status)) restored++;
        else still.push_back(id64);
        if (status != NV_OK && !*error) *error = status;
    }
    *owed = still;
    return restored;
}

std::vector<DisplayInfo> Survey(core::Pairs* own, const std::vector<uint64_t>& owed) {
    std::vector<DisplayInfo> found;
    const Api* api = Use();
    if (!api) return found;
    for (const Display& display : Displays(*api)) {
        SyncState state = ReadSync(*api, display.id);
        VrrState vrrState = ReadVrr(*api, display.id);
        unsigned modeHz = ModeHz(display.name);
        unsigned rate = modeHz ? modeHz : kAssumedHz;
        bool vrr = state.ok && InVrrMode(vrrState, state);
        if (vrr) NoteOwn(own, display.id, state.data.maxFrameInterval, rate, Contains(owed, display.id));
        std::wstring sync = L"no adaptive sync (code " + std::to_wstring(state.status) + L")";
        if (state.ok)
            sync = std::wstring(L"adaptive sync ") + ((state.data.flags & NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC) ? L"off" : L"on") +
                   L", at most " + std::to_wstring(state.data.maxFrameInterval) + L" us between refreshes (code " +
                   std::to_wstring(state.status) + L")";
        Log(L"nvidia: display %ls (id %08X, %ls): %ls; %ls", display.name.c_str(), display.id, ModeText(modeHz).c_str(), sync.c_str(),
            VrrText(vrrState).c_str());
        found.push_back({ display.id, display.name, rate, OwnMinHz(OwnInterval(*own, display.id)), vrr });
    }
    return found;
}

}  // namespace nvidia

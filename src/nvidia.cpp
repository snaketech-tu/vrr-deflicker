#include "nvidia.h"
#include "nvidia_abi.h"
#include "util.h"
#include <windows.h>
#include <algorithm>
#include <memory>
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

// nvapi64.dll, loaded and started for as long as this object lives. The driver library is
// only needed while the floor is set, held or taken off, so it is not kept in the process
// in between.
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
    Status status_ = Status::NoDriver;
    Api api_ = {};
    bool ready_ = false;
};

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

// Reads the VRR flags of a display. False if this driver cannot say.
bool ReadVrrFlags(const Api& api, uint32_t display, uint32_t* flags, int* status) {
    *status = 0;
    if (!api.GetVrrInfo) return false;
    NvGetVrrInfo info = {};
    info.version = NV_VRR_INFO_VERSION;
    *status = api.GetVrrInfo(display, &info);
    *flags = info.flags;
    return *status == NV_OK;
}

// "VRR active 1, possible 1, requested 1, display in VRR mode 1", or why it is not known.
std::wstring VrrInfoText(const Api& api, uint32_t display) {
    uint32_t flags = 0;
    int status = 0;
    if (!ReadVrrFlags(api, display, &flags, &status))
        return status ? L"VRR state unknown (code " + std::to_wstring(status) + L")" : L"VRR state unknown (driver too old)";
    auto bit = [&](uint32_t mask) { return (flags & mask) ? L"1" : L"0"; };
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
bool InVrrMode(const Api& api, uint32_t display, const SyncState& sync) {
    uint32_t flags = 0;
    int status = 0;
    if (ReadVrrFlags(api, display, &flags, &status)) return (flags & (NV_VRRINFO_DISPLAY_IN_VRR | NV_VRRINFO_POSSIBLE)) != 0;
    return sync.ok && !(sync.data.flags & NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC);
}

uint32_t Micros(uint64_t ns) { return (uint32_t)((ns + 999) / 1000); }
bool Near(uint32_t a, uint32_t b) { return a + 2 >= b && b + 2 >= a; }   // microseconds, allowing for rounding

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
};
std::vector<Held> g_held;

// The driver library stays loaded for as long as a floor is held: nothing documents whether
// the driver would otherwise quietly take it back. A plain pointer, so that nothing is torn
// down behind the app's back when the process ends.
Driver* g_holdDriver = nullptr;

void ReleaseHoldDriverIfIdle() {
    if (!g_held.empty()) return;
    delete g_holdDriver;
    g_holdDriver = nullptr;
}

std::vector<Held>::iterator FindHeld(uint32_t id) {
    return std::find_if(g_held.begin(), g_held.end(), [&](const Held& h) { return h.id == id; });
}

// The display's own interval in microseconds as noted in `own`, 0 if it is not known.
uint32_t OwnInterval(const core::Pairs& own, uint32_t id) {
    for (const auto& pair : own)
        if (pair.first == id) return (uint32_t)pair.second;
    return 0;
}

// Notes what the display has by itself: whatever the driver reports that is longer than
// `shortestFloorUs`, the shortest floor this app would set. The longest value ever seen is
// kept, so a floor that an earlier run left behind is never taken for the display's own.
void NoteOwnInterval(core::Pairs* own, uint32_t id, uint32_t reportedUs, uint32_t shortestFloorUs) {
    if (reportedUs <= shortestFloorUs + 2) return;
    auto known = std::find_if(own->begin(), own->end(), [&](const auto& pair) { return pair.first == id; });
    if (known == own->end()) own->emplace_back(id, reportedUs);
    else if (known->second < reportedUs) known->second = reportedUs;
}

// The shortest floor this app sets on a mode of that rate: the steady one.
uint32_t SteadyUs(unsigned rate) { return Micros(core::FloorIntervalNs(rate, rate, core::kFloorSlack[0])); }

unsigned OwnMinHz(uint32_t ownUs) { return ownUs ? (1000000 + ownUs / 2) / ownUs : 0; }

// Puts the floor on one display and notes it in g_held. `what` is added to its log lines.
// `note`, if given, gets the display's own interval noted (see FloorOn); `own` is where the
// display's own interval is looked up.
bool SetFloor(const Api& api, const Display& display, const core::Floor& floor, const wchar_t* what, core::Pairs* note,
              const core::Pairs& own, int* status) {
    *status = 0;
    SyncState sync = ReadSync(api, display.id);
    if (!sync.ok) {
        *status = sync.status;
        Log(L"nvidia: refresh floor%ls on %ls (id %08X): the driver reports no adaptive sync data, code %d", what,
            display.name.c_str(), display.id, sync.status);
        return false;
    }
    if (!InVrrMode(api, display.id, sync)) {
        Log(L"nvidia: refresh floor%ls on %ls (id %08X): not in G-SYNC mode, nothing to hold (%ls)", what, display.name.c_str(),
            display.id, VrrInfoText(api, display.id).c_str());
        return false;
    }
    unsigned modeHz = ModeHz(display.name);
    unsigned rate = modeHz ? modeHz : kAssumedHz;
    if (note && FindHeld(display.id) == g_held.end())   // while it holds our floor, the driver reports the floor
        NoteOwnInterval(note, display.id, sync.data.maxFrameInterval, SteadyUs(rate));
    uint32_t ownUs = OwnInterval(own, display.id);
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
            VrrInfoText(api, display.id).c_str());
        if (*status == NV_OK) {
            uint32_t reads = after.ok ? after.data.maxFrameInterval : 0;
            // Only a value the driver reports back can be watched for being dropped later.
            uint32_t expect = (Near(reads, Micros(ns)) || reads != sync.data.maxFrameInterval) ? reads : 0;
            auto held = FindHeld(display.id);
            if (held == g_held.end()) held = g_held.insert(g_held.end(), Held{});
            *held = { display.id, display.name, modeHz, expect };
            return true;
        }
        if (*status != NV_INVALID_ARGUMENT) break;   // only an interval too short for the driver is worth another try
    }
    return false;
}

// Takes the floor off one display. True if the driver accepted the display's own interval;
// false leaves the display owed. *status gets the failing status, if any.
bool ClearFloor(const Api& api, uint32_t id, bool connected, uint32_t ownUs, int* status) {
    *status = 0;
    const wchar_t* outcome;
    bool done = false;
    uint32_t reads = 0;
    SyncState sync;
    if (!connected) {
        outcome = L"not connected right now, kept for later";
    } else if (!(sync = ReadSync(api, id)).ok) {
        *status = sync.status;
        outcome = L"the driver reports no adaptive sync data, kept for later";
    } else if (!InVrrMode(api, id, sync)) {
        outcome = L"not in G-SYNC mode right now, kept for later";
    } else {
        // The display's own interval is written back explicitly. Asking for "the default"
        // (0) is all that is left when it is not known, and real drivers have been seen
        // to keep the floor then.
        int revision = 0;
        *status = WriteInterval(api, id, sync, (uint64_t)ownUs * 1000, &revision);
        done = *status == NV_OK;
        reads = ReadSync(api, id).data.maxFrameInterval;
        if (!done) outcome = L"refused, kept for later";
        else if (ownUs && Near(reads, ownUs)) outcome = L"done";
        else if (ownUs) outcome = L"accepted, but the driver reports another value";
        else if (reads == sync.data.maxFrameInterval) outcome = L"the display's own value is not known and the driver kept the floor";
        else outcome = L"done (the display's own value was not known, asked for the default)";
    }
    Log(L"nvidia: refresh floor off for display id %08X (back to its own %u us between refreshes): %ls, code %d; the driver reads %u us",
        id, ownUs, outcome, *status, reads);
    return done;
}

}  // namespace

Status Probe() {
    if (g_holdDriver && g_holdDriver->Ready()) return Status::Ready;
    return Driver().State();
}

int FloorOn(const core::Floor& floor, std::vector<uint64_t>* ids, core::Pairs* own, int* error) {
    *error = 0;
    if (!g_holdDriver) g_holdDriver = new Driver();
    if (!g_holdDriver->Ready()) {
        ReleaseHoldDriverIfIdle();
        return -1;
    }
    const Api& api = g_holdDriver->Functions();
    int held = 0;
    for (const Display& display : Displays(api)) {
        int status = 0;
        if (SetFloor(api, display, floor, L"", own, *own, &status)) {
            if (std::find(ids->begin(), ids->end(), display.id) == ids->end()) ids->push_back(display.id);
            held++;
        } else if (status != NV_OK && !*error) {
            *error = status;
        }
    }
    ReleaseHoldDriverIfIdle();   // in case nothing is held
    return held;
}

int FloorKeep(const core::Floor& floor, const core::Pairs& own) {
    if (!g_holdDriver || !g_holdDriver->Ready()) return 0;
    const Api& api = g_holdDriver->Functions();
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
        if (SetFloor(api, { held.id, held.name }, floor, L" set again", nullptr, own, &status)) again++;
    }
    return again;
}

int FloorOff(std::vector<uint64_t>* owed, const core::Pairs& own, int* error) {
    *error = 0;
    std::unique_ptr<Driver> local;
    Driver* driver = g_holdDriver;
    if (!driver) { local = std::make_unique<Driver>(); driver = local.get(); }
    if (!driver->Ready()) return -1;
    const Api& api = driver->Functions();
    std::vector<Display> connected = Displays(api);
    int restored = 0;
    std::vector<uint64_t> still;
    for (uint64_t id64 : *owed) {
        uint32_t id = (uint32_t)id64;
        bool isConnected = std::any_of(connected.begin(), connected.end(), [&](const Display& d) { return d.id == id; });
        int status = 0;
        if (ClearFloor(api, id, isConnected, OwnInterval(own, id), &status)) restored++;
        else still.push_back(id64);
        if (status != NV_OK && !*error) *error = status;
        auto held = FindHeld(id);
        if (held != g_held.end()) g_held.erase(held);   // no longer watched; what is still owed is retried later
    }
    *owed = still;
    ReleaseHoldDriverIfIdle();
    return restored;
}

std::vector<DisplayInfo> Survey(core::Pairs* own) {
    std::vector<DisplayInfo> found;
    std::unique_ptr<Driver> local;
    Driver* driver = g_holdDriver;
    if (!driver) { local = std::make_unique<Driver>(); driver = local.get(); }
    if (!driver->Ready()) return found;
    const Api& api = driver->Functions();
    for (const Display& display : Displays(api)) {
        SyncState state = ReadSync(api, display.id);
        unsigned modeHz = ModeHz(display.name);
        unsigned rate = modeHz ? modeHz : kAssumedHz;
        bool vrr = state.ok && InVrrMode(api, display.id, state);
        if (vrr && FindHeld(display.id) == g_held.end()) NoteOwnInterval(own, display.id, state.data.maxFrameInterval, SteadyUs(rate));
        std::wstring sync = L"no adaptive sync (code " + std::to_wstring(state.status) + L")";
        if (state.ok)
            sync = std::wstring(L"adaptive sync ") + ((state.data.flags & NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC) ? L"off" : L"on") +
                   L", at most " + std::to_wstring(state.data.maxFrameInterval) + L" us between refreshes (code " +
                   std::to_wstring(state.status) + L")";
        Log(L"nvidia: display %ls (id %08X, %ls): %ls; %ls", display.name.c_str(), display.id, ModeText(modeHz).c_str(), sync.c_str(),
            VrrInfoText(api, display.id).c_str());
        found.push_back({ display.id, rate, OwnMinHz(OwnInterval(*own, display.id)), vrr });
    }
    return found;
}

}  // namespace nvidia

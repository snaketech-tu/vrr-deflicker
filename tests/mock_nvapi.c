/* Test double for nvapi64.dll: one adaptive sync display, \\.\DISPLAY1 with id 80061082.
 * Its G-SYNC switch is kept in C:\vrrtest\nvsync.txt ("0" = G-SYNC off), the maximum frame
 * interval a program set in C:\vrrtest\nvfloor.txt (microseconds; no file = the panel's
 * own), so tests can set up a state and inspect what the app did. Every call that changes
 * something is logged to C:\vrrtest\nvapi.log. Struct versions are checked the way the real
 * driver checks them.
 *
 * MOCK_NV_NO_DISPLAY_API=1 hides the display functions, like a driver that predates them.
 * MOCK_NV_SYNC_REVISION_1=1 makes it reject revision 2 of the adaptive sync struct.
 * MOCK_NV_FLOOR_MIN_US=n makes it reject maximum frame intervals shorter than n microseconds.
 * MOCK_NV_OWN_US=n gives the panel another lowest rate than 48 Hz (n = its longest interval).
 * MOCK_NV_NO_DISPLAYS=1 drives no display, like a laptop whose screen is on the integrated graphics.
 * Like a real panel's, intervals longer than its own are refused.
 * While C:\vrrtest\nvinitfail.txt exists the driver does not start (as at logon, or during a
 * driver restart); while C:\vrrtest\nvrefuse.txt exists it refuses every floor. */
#include <windows.h>
#include <stdio.h>
#include "../src/nvidia_abi.h"

static void Trace(const char* format, ...) {
    FILE* f = _wfopen(L"C:\\vrrtest\\nvapi.log", L"a");
    if (!f) return;
    va_list args;
    va_start(args, format);
    vfprintf(f, format, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
}

static int FileExists(const wchar_t* path) { return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; }
static int __cdecl Initialize(void) {
    if (FileExists(L"C:\\vrrtest\\nvinitfail.txt")) { Trace("NvAPI start refused"); return -1; }
    Trace("Initialize");
    return NV_OK;
}
static int __cdecl Unload(void) { Trace("Unload"); return NV_OK; }

#define DISPLAY_ID 0x80061082u
#define EDID_FLOOR_US 20833u   /* what the driver reports while no program set a floor: the panel's 48 Hz */
static const wchar_t* kSync = L"C:\\vrrtest\\nvsync.txt";
static const wchar_t* kFloor = L"C:\\vrrtest\\nvfloor.txt";

static int EnvSet(const char* name) { char value[8]; return GetEnvironmentVariableA(name, value, 8) > 0; }
static unsigned EnvNumber(const char* name) { char value[16]; return GetEnvironmentVariableA(name, value, 16) ? (unsigned)atoi(value) : 0; }
static int SyncIsOn(void) {
    FILE* f = _wfopen(kSync, L"r");
    if (!f) return 1;
    int c = fgetc(f);
    fclose(f);
    return c != '0';
}
static void SyncWrite(int on) {
    FILE* f = _wfopen(kSync, L"w");
    if (!f) return;
    fputc(on ? '1' : '0', f);
    fclose(f);
}
/* The maximum frame interval a program set, in microseconds; 0 = the panel's own. */
static unsigned FloorRead(void) {
    FILE* f = _wfopen(kFloor, L"r");
    if (!f) return 0;
    unsigned us = 0;
    if (fscanf(f, "%u", &us) != 1) us = 0;
    fclose(f);
    return us;
}
static void FloorWrite(unsigned us) {
    FILE* f = _wfopen(kFloor, L"w");
    if (!f) return;
    fprintf(f, "%u", us);
    fclose(f);
}
static int __cdecl GetDisplayIdByDisplayName(const char* name, uint32_t* id) {
    if (EnvSet("MOCK_NV_NO_DISPLAYS") || strcmp(name, "\\\\.\\DISPLAY1")) { Trace("GetDisplayIdByDisplayName(%s) -> not ours", name); return -5; }
    *id = DISPLAY_ID;
    return NV_OK;
}
static int __cdecl GetAdaptiveSyncData(uint32_t display, NvGetAdaptiveSyncData* data) {
    if (display != DISPLAY_ID) return -5;
    if (data->version != NV_GET_SYNC_VERSION) return NV_INCOMPATIBLE_STRUCT_VERSION;
    unsigned floor = FloorRead();
    unsigned own = EnvNumber("MOCK_NV_OWN_US");
    data->maxFrameInterval = floor ? floor : own ? own : EDID_FLOOR_US;
    data->flags = SyncIsOn() ? 0 : NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC;
    return NV_OK;
}
/* MOCK_NV_FLOOR_MIN_US=n: turns down intervals shorter than n microseconds, as a driver might. */
static int __cdecl SetAdaptiveSyncData(uint32_t display, NvSetAdaptiveSyncData* data) {
    if (display != DISPLAY_ID) return -5;
    int revision = data->version == NV_SET_SYNC_VERSION(2) ? 2 : data->version == NV_SET_SYNC_VERSION(1) ? 1 : 0;
    if (!revision || (revision == 2 && EnvSet("MOCK_NV_SYNC_REVISION_1"))) {
        Trace("SetAdaptiveSyncData: bad version %08X", data->version);
        return NV_INCOMPATIBLE_STRUCT_VERSION;
    }
    int off = (data->flags & NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC) != 0;
    unsigned us = revision == 2 ? (unsigned)((data->maxFrameIntervalNs + 999) / 1000) : data->maxFrameInterval;
    if (revision == 2 && data->maxFrameInterval && data->maxFrameInterval != us) {
        Trace("SetAdaptiveSyncData: microseconds %u and nanoseconds %llu disagree", data->maxFrameInterval, data->maxFrameIntervalNs);
        return -5;
    }
    unsigned own = EnvNumber("MOCK_NV_OWN_US");
    if (!own) own = EDID_FLOOR_US;
    if (us && (off || !SyncIsOn() || us < EnvNumber("MOCK_NV_FLOOR_MIN_US") || us > own + 2 ||
               FileExists(L"C:\\vrrtest\\nvrefuse.txt"))) {
        Trace("SetAdaptiveSyncData(%08X, off=%d, interval=%u us, revision %d) -> refused", display, off, us, revision);
        return -5;
    }
    if (off != !SyncIsOn()) SyncWrite(!off);
    /* As seen on a real driver (RTX 5070 Ti, 2026): an interval of 0, documented as "use the
     * display's default", is accepted but leaves a floor that was set in place. */
    if (us) FloorWrite(us);
    Trace("SetAdaptiveSyncData(%08X, off=%d, interval=%u us, revision %d)", display, off, us, revision);
    return NV_OK;
}
static int __cdecl GetVrrInfo(uint32_t display, NvGetVrrInfo* info) {
    if (display != DISPLAY_ID) return -5;
    if (info->version != NV_VRR_INFO_VERSION) return NV_INCOMPATIBLE_STRUCT_VERSION;
    info->flags = SyncIsOn() ? NV_VRRINFO_POSSIBLE | NV_VRRINFO_ENABLED | NV_VRRINFO_REQUESTED | NV_VRRINFO_DISPLAY_IN_VRR : 0;
    return NV_OK;
}

__declspec(dllexport) void* __cdecl nvapi_QueryInterface(uint32_t id) {
    if (EnvSet("MOCK_NV_NO_DISPLAY_API") &&
        (id == NVID_DISP_GetDisplayIdByDisplayName || id == NVID_DISP_GetAdaptiveSyncData ||
         id == NVID_DISP_SetAdaptiveSyncData || id == NVID_Disp_GetVRRInfo))
        return NULL;
    switch (id) {
    case NVID_DISP_GetDisplayIdByDisplayName: return (void*)GetDisplayIdByDisplayName;
    case NVID_DISP_GetAdaptiveSyncData: return (void*)GetAdaptiveSyncData;
    case NVID_DISP_SetAdaptiveSyncData: return (void*)SetAdaptiveSyncData;
    case NVID_Disp_GetVRRInfo: return (void*)GetVrrInfo;
    case NVID_Initialize: return (void*)Initialize;
    case NVID_Unload: return (void*)Unload;
    }
    return NULL;
}

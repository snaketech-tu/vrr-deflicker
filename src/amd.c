#include "amd.h"
#include "adlx_abi.h"
#include <windows.h>

static HMODULE g_dll;
static void* g_system;      /* IADLXSystem, a singleton owned by the DLL */
static int g_tried;

static void Release(void* object) {
    if (object) ((AdlxReleaseFn)ADLX_SLOT(object, ADLX_SLOT_Release))(object);
}

int AmdAvailable(void) {
    if (g_tried) return g_system != NULL;
    g_tried = 1;
    /* System32 only: never pick up a DLL from beside the exe */
    g_dll = LoadLibraryExW(L"amdadlx64.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!g_dll) return 0;
    AdlxInitializeFn initialize = (AdlxInitializeFn)(void*)GetProcAddress(g_dll, "ADLXInitialize");
    if (!initialize) return 0;
    AdlxResult result = initialize(ADLX_VERSION_CURRENT, &g_system);
    if (!ADLX_GOOD(result) || !g_system) {
        /* an older driver may turn down a newer SDK version */
        g_system = NULL;
        result = initialize(ADLX_VERSION_FIRST, &g_system);
        if (!ADLX_GOOD(result)) g_system = NULL;
    }
    return g_system != NULL;
}

void AmdShutdown(void) {
    if (g_system && g_dll) {
        AdlxTerminateFn terminate = (AdlxTerminateFn)(void*)GetProcAddress(g_dll, "ADLXTerminate");
        if (terminate) terminate();
    }
    if (g_dll) FreeLibrary(g_dll);
    g_dll = NULL;
    g_system = NULL;
    g_tried = 0;
}

static int IndexOf(const unsigned long long* ids, int count, unsigned long long id) {
    for (int i = 0; i < count; i++)
        if (ids[i] == id) return i;
    return -1;
}

/* Shared walk over the connected displays.
 * enable = 0: FreeSync off wherever it is on; ids of changed displays are appended to ids.
 * enable = 1: FreeSync on for the displays in ids; handled ids are removed from ids. */
static int ForEachDisplay(int enable, unsigned long long* ids, int* count, int maxIds, int* error) {
    *error = 0;
    if (!AmdAvailable()) return -1;
    void *services = NULL, *list = NULL;
    AdlxResult result = ((AdlxGetObjectFn)ADLX_SLOT(g_system, ADLX_SLOT_System_GetDisplaysServices))(g_system, &services);
    if (!ADLX_GOOD(result) || !services) { *error = result ? result : -1; return -1; }
    result = ((AdlxGetObjectFn)ADLX_SLOT(services, ADLX_SLOT_DisplayServices_GetDisplays))(services, &list);
    if (!ADLX_GOOD(result) || !list) { *error = result ? result : -1; Release(services); return -1; }

    int changed = 0;
    unsigned int displays = ((AdlxSizeFn)ADLX_SLOT(list, ADLX_SLOT_DisplayList_Size))(list);
    for (unsigned int i = 0; i < displays; i++) {
        void *display = NULL, *freeSync = NULL;
        result = ((AdlxAtFn)ADLX_SLOT(list, ADLX_SLOT_DisplayList_At))(list, i, &display);
        if (!ADLX_GOOD(result) || !display) continue;
        size_t uniqueId = 0;
        unsigned char supported = 0, on = 0;
        result = ((AdlxUniqueIdFn)ADLX_SLOT(display, ADLX_SLOT_Display_UniqueId))(display, &uniqueId);
        if (ADLX_GOOD(result))
            result = ((AdlxGetForDisplayFn)ADLX_SLOT(services, ADLX_SLOT_DisplayServices_GetFreeSync))(services, display, &freeSync);
        if (ADLX_GOOD(result) && freeSync) {
            ((AdlxGetBoolFn)ADLX_SLOT(freeSync, ADLX_SLOT_FreeSync_IsSupported))(freeSync, &supported);
            ((AdlxGetBoolFn)ADLX_SLOT(freeSync, ADLX_SLOT_FreeSync_IsEnabled))(freeSync, &on);
            unsigned long long id = (unsigned long long)uniqueId;
            int owed = IndexOf(ids, *count, id);
            if (!enable && supported && on && (owed >= 0 || *count < maxIds)) {
                result = ((AdlxSetBoolFn)ADLX_SLOT(freeSync, ADLX_SLOT_FreeSync_SetEnabled))(freeSync, 0);
                if (ADLX_GOOD(result)) {
                    changed++;
                    if (owed < 0) ids[(*count)++] = id;
                } else if (!*error) {
                    *error = result;
                }
            } else if (enable && owed >= 0) {
                /* already on (the user switched it back by hand) also settles the debt */
                result = (supported && !on) ? ((AdlxSetBoolFn)ADLX_SLOT(freeSync, ADLX_SLOT_FreeSync_SetEnabled))(freeSync, 1) : 0;
                if (ADLX_GOOD(result)) {
                    if (supported && !on) changed++;
                    ids[owed] = ids[--(*count)];
                } else if (!*error) {
                    *error = result;
                }
            }
        }
        Release(freeSync);
        Release(display);
    }
    Release(list);
    Release(services);
    return changed;
}

int AmdFreeSyncOff(unsigned long long* ids, int maxIds, int* error) {
    int count = 0;
    int changed = ForEachDisplay(0, ids, &count, maxIds, error);
    return changed < 0 ? -1 : count;
}

int AmdFreeSyncOn(unsigned long long* ids, int* count, int* error) {
    return ForEachDisplay(1, ids, count, *count, error);
}

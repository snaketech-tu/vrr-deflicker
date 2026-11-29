/* Test double for amdadlx64.dll: two displays, one with FreeSync (id 1001, on by default)
 * and one without (id 1002). FreeSync state lives in C:\vrrtest\adlx_state.txt so it
 * survives the app being killed; calls are logged to C:\vrrtest\adlx.log. Objects are
 * reference-counted and ADLXTerminate logs how many were leaked.
 *
 * MOCK_ADLX_MIN_VERSION_FAIL=1 makes it turn down the current SDK version, like an old driver. */
#include <windows.h>
#include <stdio.h>
#include "../src/adlx_abi.h"

#define SLOTS 16
typedef struct { void** vtable; int kind; int index; } Object;   /* kind: 0 system, 1 services, 2 list, 3 display, 4 freesync */

static void* g_tables[5][SLOTS];
static Object g_system = { g_tables[0], 0, 0 };
static int g_live;
static const unsigned long long kIds[2] = { 1001, 1002 };
static const int kSupported[2] = { 1, 0 };

static void Trace(const char* format, ...) {
    FILE* f = _wfopen(L"C:\\vrrtest\\adlx.log", L"a");
    if (!f) return;
    va_list args;
    va_start(args, format);
    vfprintf(f, format, args);
    va_end(args);
    fputc('\n', f);
    fclose(f);
}
static int ReadState(void) {
    int on = 1;
    FILE* f = _wfopen(L"C:\\vrrtest\\adlx_state.txt", L"r");
    if (f) { if (fscanf(f, "%d", &on) != 1) on = 1; fclose(f); }
    return on;
}
static void WriteState(int on) {
    FILE* f = _wfopen(L"C:\\vrrtest\\adlx_state.txt", L"w");
    if (f) { fprintf(f, "%d\n", on); fclose(f); }
}
static Object* New(int kind, int index) {
    Object* object = (Object*)calloc(1, sizeof(Object));
    object->vtable = g_tables[kind];
    object->kind = kind;
    object->index = index;
    g_live++;
    return object;
}

static long __stdcall ObjRelease(void* self) { free(self); g_live--; return 0; }
static AdlxResult __stdcall GetDisplaysServices(void* self, void** out) { (void)self; *out = New(1, 0); return 0; }
static AdlxResult __stdcall GetDisplays(void* self, void** out) { (void)self; *out = New(2, 0); return 0; }
static unsigned int __stdcall ListSize(void* self) { (void)self; return 2; }
static AdlxResult __stdcall ListAt(void* self, unsigned int index, void** out) {
    (void)self;
    if (index >= 2) return 3;
    *out = New(3, (int)index);
    return 0;
}
static AdlxResult __stdcall UniqueId(void* self, size_t* id) { *id = (size_t)kIds[((Object*)self)->index]; return 0; }
static AdlxResult __stdcall GetFreeSync(void* self, void* display, void** out) {
    (void)self;
    *out = New(4, ((Object*)display)->index);
    return 0;
}
static AdlxResult __stdcall IsSupported(void* self, unsigned char* value) { *value = (unsigned char)kSupported[((Object*)self)->index]; return 0; }
static AdlxResult __stdcall IsEnabled(void* self, unsigned char* value) {
    int index = ((Object*)self)->index;
    *value = (unsigned char)(kSupported[index] && ReadState());
    return 0;
}
static AdlxResult __stdcall SetEnabled(void* self, unsigned char value) {
    int index = ((Object*)self)->index;
    if (!kSupported[index]) return 3;
    WriteState(value != 0);
    Trace("SetEnabled(%llu, %d)", kIds[index], value != 0);
    return 0;
}
static AdlxResult __stdcall Trap(void* self) { (void)self; Trace("ERROR: unexpected vtable slot called"); return 3; }

__declspec(dllexport) AdlxResult __cdecl ADLXInitialize(unsigned long long version, void** system) {
    char value[8];
    if (version == ADLX_VERSION_CURRENT && GetEnvironmentVariableA("MOCK_ADLX_MIN_VERSION_FAIL", value, 8)) {
        Trace("ADLXInitialize(current) -> refused");
        return 3;
    }
    for (int kind = 0; kind < 5; kind++)
        for (int slot = 0; slot < SLOTS; slot++) g_tables[kind][slot] = (void*)Trap;
    g_tables[0][ADLX_SLOT_System_GetDisplaysServices] = (void*)GetDisplaysServices;
    for (int kind = 1; kind < 5; kind++) g_tables[kind][ADLX_SLOT_Release] = (void*)ObjRelease;
    g_tables[1][ADLX_SLOT_DisplayServices_GetDisplays] = (void*)GetDisplays;
    g_tables[1][ADLX_SLOT_DisplayServices_GetFreeSync] = (void*)GetFreeSync;
    g_tables[2][ADLX_SLOT_DisplayList_Size] = (void*)ListSize;
    g_tables[2][ADLX_SLOT_DisplayList_At] = (void*)ListAt;
    g_tables[3][ADLX_SLOT_Display_UniqueId] = (void*)UniqueId;
    g_tables[4][ADLX_SLOT_FreeSync_IsSupported] = (void*)IsSupported;
    g_tables[4][ADLX_SLOT_FreeSync_IsEnabled] = (void*)IsEnabled;
    g_tables[4][ADLX_SLOT_FreeSync_SetEnabled] = (void*)SetEnabled;
    *system = &g_system;
    Trace("ADLXInitialize(%s)", version == ADLX_VERSION_CURRENT ? "current" : "first");
    return 0;
}
__declspec(dllexport) AdlxResult __cdecl ADLXTerminate(void) {
    Trace("ADLXTerminate, leaked objects: %d", g_live);
    return 0;
}

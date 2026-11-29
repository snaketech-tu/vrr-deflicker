/* The slice of AMD's ADLX driver interface used by this app: the per-display FreeSync switch.
 *
 * amdadlx64.dll (part of the Radeon driver) exports ADLXInitialize, which returns an
 * IADLXSystem. ADLX objects are COM-style: the object starts with a pointer to a table of
 * function pointers. Only the table slots used here are named; tests/abi_check.sh compares
 * the slot numbers against AMD's ADLX SDK headers (github.com/GPUOpen-LibrariesAndSDKs/ADLX).
 *
 * Plain C so the test double in tests/ can share it. */
#pragma once
#include <stddef.h>

typedef int AdlxResult;   /* 0 OK, 1 already enabled, 2 already initialized; everything else is an error */
#define ADLX_GOOD(result) ((result) >= 0 && (result) <= 2)

/* ADLXInitialize takes the SDK version the caller was written against. */
#define ADLX_MAKE_VERSION(major, minor, release, build) \
    (((unsigned long long)(major) << 48) | ((unsigned long long)(minor) << 32) | \
     ((unsigned long long)(release) << 16) | (unsigned long long)(build))
#define ADLX_VERSION_CURRENT ADLX_MAKE_VERSION(2, 0, 0, 125)
#define ADLX_VERSION_FIRST   ADLX_MAKE_VERSION(1, 0, 0, 0)

typedef AdlxResult (__cdecl *AdlxInitializeFn)(unsigned long long version, void** system);
typedef AdlxResult (__cdecl *AdlxTerminateFn)(void);

enum {
    ADLX_SLOT_Release = 1,                 /* every reference-counted interface */
    ADLX_SLOT_System_GetDisplaysServices = 3,
    ADLX_SLOT_DisplayServices_GetDisplays = 4,
    ADLX_SLOT_DisplayServices_GetFreeSync = 9,
    ADLX_SLOT_DisplayList_Size = 3,
    ADLX_SLOT_DisplayList_At = 11,
    ADLX_SLOT_Display_UniqueId = 13,
    ADLX_SLOT_FreeSync_IsSupported = 3,
    ADLX_SLOT_FreeSync_IsEnabled = 4,
    ADLX_SLOT_FreeSync_SetEnabled = 5
};

/* Signatures of those slots; the first argument is always the object itself. */
typedef long (__stdcall *AdlxReleaseFn)(void* self);
typedef AdlxResult (__stdcall *AdlxGetObjectFn)(void* self, void** object);
typedef AdlxResult (__stdcall *AdlxGetForDisplayFn)(void* self, void* display, void** object);
typedef unsigned int (__stdcall *AdlxSizeFn)(void* self);
typedef AdlxResult (__stdcall *AdlxAtFn)(void* self, unsigned int index, void** item);
typedef AdlxResult (__stdcall *AdlxUniqueIdFn)(void* self, size_t* id);
typedef AdlxResult (__stdcall *AdlxGetBoolFn)(void* self, unsigned char* value);
typedef AdlxResult (__stdcall *AdlxSetBoolFn)(void* self, unsigned char value);

#define ADLX_SLOT(object, slot) ((*(void***)(object))[slot])

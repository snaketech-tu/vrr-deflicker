#!/bin/bash
# Checks the hand-written driver interface declarations (src/nvidia_abi.h, src/adlx_abi.h)
# against the vendors' own SDK headers, which are downloaded into build/vendor (not kept in
# the repository). Needs curl, python3 and x86_64-w64-mingw32-gcc.
set -eu
cd "$(dirname "$0")/.."
V=build/vendor
mkdir -p $V/nvapi $V/adlx $V/shim
fetch() { [ -s "$2" ] || curl -fsSL -m 120 -o "$2" "$1"; }
NV=https://raw.githubusercontent.com/NVIDIA/nvapi/main
AMD=https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/ADLX/main/SDK/Include
for f in nvapi.h nvapi_interface.h nvapi_lite_common.h; do fetch $NV/$f $V/nvapi/$f; done
for f in ADLX.h ADLXDefines.h ADLXStructures.h ADLXVersion.h ISystem.h IDisplays.h IDisplaySettings.h ICollections.h IChangedEvent.h; do
    fetch $AMD/$f $V/adlx/$f
done
echo '#include <windows.h>' > $V/shim/Windows.h   # AMD's headers spell it with a capital W

# --- NVIDIA: nvapi.h does not compile outside MSVC, so the relevant parts are lifted out.
python3 - "$V" <<'PY'
import re, sys
v = sys.argv[1]
nvapi = open(f"{v}/nvapi/nvapi.h", encoding="latin-1").read()
out = ['#include <stddef.h>', '#include "../../src/nvidia_abi.h"',
       'typedef unsigned int NvU32; typedef unsigned short NvU16; typedef unsigned char NvU8;',
       'typedef unsigned long long NvU64; typedef float NvF32;',
       '#define MAKE_NVAPI_VERSION(typeName,ver) (NvU32)(sizeof(typeName) | ((ver)<<16))']
def check(expr, what): out.append(f'_Static_assert({expr}, "{what}");')
# adaptive sync and VRR info structs
for name in ("NV_GET_ADAPTIVE_SYNC_DATA_V1", "NV_SET_ADAPTIVE_SYNC_DATA_V1", "NV_GET_VRR_INFO_V1"):
    block = re.search(r"typedef struct _%s\b.*?\} %s;" % (name, name), nvapi, re.S)
    assert block, f"{name} is not in nvapi.h"
    out.append(block.group(0))
for macro in ("NV_GET_ADAPTIVE_SYNC_DATA_VER1", "NV_SET_ADAPTIVE_SYNC_DATA_VER1", "NV_SET_ADAPTIVE_SYNC_DATA_VER2", "NV_GET_VRR_INFO_VER1"):
    line = re.search(r"#define %s\s.*" % macro, nvapi)
    assert line, f"{macro} is not in nvapi.h"
    out.append(line.group(0))
check("NV_GET_SYNC_VERSION == NV_GET_ADAPTIVE_SYNC_DATA_VER1", "get adaptive sync version")
check("NV_SET_SYNC_VERSION(1) == NV_SET_ADAPTIVE_SYNC_DATA_VER1", "set adaptive sync version 1")
check("NV_SET_SYNC_VERSION(2) == NV_SET_ADAPTIVE_SYNC_DATA_VER2", "set adaptive sync version 2")
check("NV_VRR_INFO_VERSION == NV_GET_VRR_INFO_VER1", "vrr info version")
for mine, theirs, fields in (("NvGetAdaptiveSyncData", "NV_GET_ADAPTIVE_SYNC_DATA_V1", ("maxFrameInterval", "lastFlipRefreshCount", "lastFlipTimeStamp", "flipToken")),
                             ("NvSetAdaptiveSyncData", "NV_SET_ADAPTIVE_SYNC_DATA_V1", ("maxFrameInterval", "reserved1", "maxFrameIntervalNs", "reservedEx")),
                             ("NvGetVrrInfo", "NV_GET_VRR_INFO_V1", ("reservedEx",))):
    for field in fields: check(f"offsetof({mine}, {field}) == offsetof({theirs}, {field})", f"{mine}.{field}")
# the flag words: our masks against the vendor's bit-fields (checked at run time below)
flag_checks = []
for mine, theirs, flag_field, pairs in (
        ("NvGetAdaptiveSyncData", "NV_GET_ADAPTIVE_SYNC_DATA_V1", "maxFrameInterval", (("bDisableAdaptiveSync", "NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC"), ("bDisableFrameSplitting", "NV_SYNC_FLAG_DISABLE_FRAME_SPLITTING"))),
        ("NvSetAdaptiveSyncData", "NV_SET_ADAPTIVE_SYNC_DATA_V1", "maxFrameInterval", (("bDisableAdaptiveSync", "NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC"), ("bDisableFrameSplitting", "NV_SYNC_FLAG_DISABLE_FRAME_SPLITTING"))),
        ("NvGetVrrInfo", "NV_GET_VRR_INFO_V1", "version", (("bIsVRREnabled", "NV_VRRINFO_ENABLED"), ("bIsVRRPossible", "NV_VRRINFO_POSSIBLE"), ("bIsVRRRequested", "NV_VRRINFO_REQUESTED"),
                                                          ("bIsVRRIndicatorEnabled", "NV_VRRINFO_INDICATOR"), ("bIsDisplayInVRRMode", "NV_VRRINFO_DISPLAY_IN_VRR")))):
    for bit, mask in pairs:
        flag_checks.append(f'{{ {theirs} t; {mine} m; memset(&t, 0, sizeof t); t.{bit} = 1; memcpy(&m, &t, sizeof m); if (m.flags != {mask}) {{ printf("{mine}.flags: {bit} is not {mask}\\n"); bad = 1; }} }}')
open(f"{v}/nvidia_flags.c", "w").write("\n".join(["#include <string.h>", "#include <stdio.h>"] + out) + "\nint main(void) { int bad = 0;\n" + "\n".join(flag_checks) + "\nreturn bad; }\n")
# function ids
table = dict(re.findall(r'\{\s*"NvAPI_(\w+)",\s*(0x[0-9a-fA-F]+)\s*\}', open(f"{v}/nvapi/nvapi_interface.h").read()))
mine = re.findall(r'#define NVID_(\w+)\s+(0x[0-9A-Fa-f]+)u', open("src/nvidia_abi.h").read())
assert len(mine) >= 6, "function ids not found in src/nvidia_abi.h"
for name, value in mine:
    assert name in table, f"NvAPI_{name} is not in nvapi_interface.h"
    assert int(table[name], 16) == int(value, 16), f"NvAPI_{name}: {value} vs {table[name]}"
# status codes
common = open(f"{v}/nvapi/nvapi_lite_common.h", encoding="latin-1").read()
status = {n: int(x) for n, x in re.findall(r'NVAPI_(\w+)\s*=\s*(-?\d+)\s*,', common)}
for name, value in re.findall(r'\bNV_(\w+) = (-?\d+)', open("src/nvidia_abi.h").read()):
    assert status[name] == int(value), f"NVAPI_{name}: {value} vs {status[name]}"
open(f"{v}/nvidia_check.c", "w").write("\n".join(out) + "\nint main(void) { return 0; }\n")
print(f"NVIDIA: {len(mine)} function ids and the status codes match")
PY
x86_64-w64-mingw32-gcc -std=c11 -fsyntax-only $V/nvidia_check.c
# bit-field positions cannot be asserted at compile time: build a tiny program that sets each
# vendor bit-field and looks at where it landed (-mms-bitfields: lay them out as MSVC does)
flags=$(mktemp)
gcc -std=c11 -mms-bitfields -o "$flags" $V/nvidia_flags.c
"$flags"
rm -f "$flags"
echo "NVIDIA: struct layouts match"

# --- AMD: the SDK ships a C interface with explicit vtables, so offsets can be compared directly.
cat > $V/adlx_check.c <<'C'
#include <stddef.h>
#include "ADLX.h"
#include "IDisplays.h"
#include "IDisplaySettings.h"
#include "../../src/adlx_abi.h"
#define SLOT_OF(table, member) (offsetof(table, member) / sizeof(void*))
_Static_assert(SLOT_OF(IADLXSystemVtbl, GetDisplaysServices) == ADLX_SLOT_System_GetDisplaysServices, "system");
_Static_assert(SLOT_OF(IADLXDisplayServicesVtbl, Release) == ADLX_SLOT_Release, "services release");
_Static_assert(SLOT_OF(IADLXDisplayServicesVtbl, GetDisplays) == ADLX_SLOT_DisplayServices_GetDisplays, "get displays");
_Static_assert(SLOT_OF(IADLXDisplayServicesVtbl, GetFreeSync) == ADLX_SLOT_DisplayServices_GetFreeSync, "get freesync");
_Static_assert(SLOT_OF(IADLXDisplayListVtbl, Release) == ADLX_SLOT_Release, "list release");
_Static_assert(SLOT_OF(IADLXDisplayListVtbl, Size) == ADLX_SLOT_DisplayList_Size, "list size");
_Static_assert(SLOT_OF(IADLXDisplayListVtbl, At_DisplayList) == ADLX_SLOT_DisplayList_At, "list at");
_Static_assert(SLOT_OF(IADLXDisplayVtbl, Release) == ADLX_SLOT_Release, "display release");
_Static_assert(SLOT_OF(IADLXDisplayVtbl, UniqueId) == ADLX_SLOT_Display_UniqueId, "unique id");
_Static_assert(SLOT_OF(IADLXFreeSyncVtbl, Release) == ADLX_SLOT_Release, "freesync release");
_Static_assert(SLOT_OF(IADLXFreeSyncVtbl, IsSupported) == ADLX_SLOT_FreeSync_IsSupported, "is supported");
_Static_assert(SLOT_OF(IADLXFreeSyncVtbl, IsEnabled) == ADLX_SLOT_FreeSync_IsEnabled, "is enabled");
_Static_assert(SLOT_OF(IADLXFreeSyncVtbl, SetEnabled) == ADLX_SLOT_FreeSync_SetEnabled, "set enabled");
_Static_assert(sizeof(adlx_bool) == sizeof(unsigned char), "bool");
_Static_assert(sizeof(adlx_size) == sizeof(size_t), "size");
_Static_assert(sizeof(adlx_uint) == sizeof(unsigned int), "uint");
_Static_assert(ADLX_VERSION_CURRENT >= ADLX_VERSION_FIRST && ADLX_VERSION_CURRENT <= ADLX_FULL_VERSION, "version");
_Static_assert(sizeof(ADLX_RESULT) == sizeof(AdlxResult), "result type");
_Static_assert(ADLX_OK == 0 && ADLX_ALREADY_ENABLED == 1 && ADLX_ALREADY_INITIALIZED == 2, "result codes");
/* signatures: assigning our typedefs from the SDK's vtable members must type-check */
static void Signatures(IADLXDisplayServices* s, IADLXDisplayList* l, IADLXDisplay* d, IADLXDisplayFreeSync* f) {
    ADLX_RESULT (__stdcall *a)(IADLXDisplayServices*, IADLXDisplay*, IADLXDisplayFreeSync**) = s->pVtbl->GetFreeSync; (void)a;
    adlx_uint (__stdcall *b)(IADLXDisplayList*) = l->pVtbl->Size; (void)b;
    ADLX_RESULT (__stdcall *c)(IADLXDisplayList*, const adlx_uint, IADLXDisplay**) = l->pVtbl->At_DisplayList; (void)c;
    ADLX_RESULT (__stdcall *e)(IADLXDisplay*, adlx_size*) = d->pVtbl->UniqueId; (void)e;
    ADLX_RESULT (__stdcall *g)(IADLXDisplayFreeSync*, adlx_bool*) = f->pVtbl->IsEnabled; (void)g;
    ADLX_RESULT (__stdcall *h)(IADLXDisplayFreeSync*, adlx_bool) = f->pVtbl->SetEnabled; (void)h;
}
int main(void) { (void)Signatures; return 0; }
C
x86_64-w64-mingw32-gcc -std=c11 -w -fsyntax-only -I$V/shim -I$V/adlx $V/adlx_check.c
grep -q '"ADLXInitialize"' $V/adlx/ADLX.h && grep -q '"ADLXTerminate"' $V/adlx/ADLX.h && grep -q 'amdadlx64.dll' $V/adlx/ADLX.h
echo "AMD: vtable slots, types, result codes and export names match"
echo "driver interface declarations match the vendor headers"

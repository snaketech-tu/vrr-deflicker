/* The slice of NVIDIA's NVAPI used by this app: the per-display adaptive sync (G-SYNC) data,
 * which holds the refresh floor.
 *
 * nvapi64.dll exports one function, nvapi_QueryInterface(id), which hands out every other
 * function by id. The ids, structs and constants below mirror NVIDIA's public headers
 * (github.com/NVIDIA/nvapi: nvapi.h, nvapi_interface.h, nvapi_lite_common.h);
 * tests/abi_check.sh compares them against those headers.
 *
 * Plain C so the test double in tests/ can share it. */
#pragma once
#include <stdint.h>

#pragma pack(push, 8)
/* NV_GET_ADAPTIVE_SYNC_DATA_V1 */
typedef struct {
    uint32_t version;
    uint32_t maxFrameInterval;       /* microseconds */
    uint32_t flags;                  /* NV_SYNC_FLAG_* */
    uint32_t lastFlipRefreshCount;
    uint64_t lastFlipTimeStamp;
    uint32_t flipToken;
    uint32_t reservedEx[3];
} NvGetAdaptiveSyncData;

/* NV_SET_ADAPTIVE_SYNC_DATA_V1 (struct revisions 1 and 2 have the same size) */
typedef struct {
    uint32_t version;
    uint32_t maxFrameInterval;       /* deprecated in revision 2 */
    uint32_t flags;                  /* NV_SYNC_FLAG_* */
    uint32_t reserved1;
    uint64_t maxFrameIntervalNs;     /* nanoseconds; 0 is documented as "the display's default" */
    uint32_t reservedEx[4];
} NvSetAdaptiveSyncData;

/* NV_GET_VRR_INFO_V1 */
typedef struct {
    uint32_t version;
    uint32_t flags;                  /* NV_VRRINFO_* */
    uint32_t reservedEx[4];
} NvGetVrrInfo;
#pragma pack(pop)

/* The flag words above are bit-fields in NVIDIA's header, first field in the lowest bit. */
#define NV_SYNC_FLAG_DISABLE_ADAPTIVE_SYNC   1u
#define NV_SYNC_FLAG_DISABLE_FRAME_SPLITTING 2u
#define NV_VRRINFO_ENABLED         1u    /* VRR is currently active on the display */
#define NV_VRRINFO_POSSIBLE        2u
#define NV_VRRINFO_REQUESTED       4u
#define NV_VRRINFO_INDICATOR       8u
#define NV_VRRINFO_DISPLAY_IN_VRR  16u

/* Struct "version" fields are size | (revision << 16). */
#define NV_STRUCT_VERSION(size, revision) ((uint32_t)(size) | ((uint32_t)(revision) << 16))
#define NV_GET_SYNC_VERSION NV_STRUCT_VERSION(sizeof(NvGetAdaptiveSyncData), 1)
#define NV_SET_SYNC_VERSION(revision) NV_STRUCT_VERSION(sizeof(NvSetAdaptiveSyncData), revision)   /* 1 or 2 */
#define NV_VRR_INFO_VERSION NV_STRUCT_VERSION(sizeof(NvGetVrrInfo), 1)

/* nvapi_QueryInterface ids */
#define NVID_Initialize                     0x0150E828u
#define NVID_Unload                         0xD22BDD7Eu
#define NVID_DISP_GetDisplayIdByDisplayName 0xAE457190u
#define NVID_DISP_GetAdaptiveSyncData       0xB73D1EE9u
#define NVID_DISP_SetAdaptiveSyncData       0x3EEBBA1Du
#define NVID_Disp_GetVRRInfo                0xDF8FDA57u

enum {  /* NvAPI_Status */
    NV_OK = 0,
    NV_INVALID_ARGUMENT = -5,
    NV_INCOMPATIBLE_STRUCT_VERSION = -9,
    NV_DATA_NOT_FOUND = -121
};

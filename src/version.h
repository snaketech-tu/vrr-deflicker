/* The app's version, in one place: the exe's version resource (res/app.rc), the log and the
 * welcome dialog read it from here, and the release workflow checks that a v* tag matches. */
#pragma once
#define VRR_VERSION_MAJOR 1
#define VRR_VERSION_MINOR 2
#define VRR_VERSION_PATCH 0
#define VRR_VERSION_TEXT "1.2.0"
#define VRR_WIDEN2(x) L##x
#define VRR_WIDEN(x) VRR_WIDEN2(x)
#define VRR_VERSION_W VRR_WIDEN(VRR_VERSION_TEXT)

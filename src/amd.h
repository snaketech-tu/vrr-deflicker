/* AMD fix: switches FreeSync off per display while a listed program has focus, and back on
 * afterwards. AMD's driver interface has no per-program FreeSync switch. */
#pragma once
#ifdef __cplusplus
extern "C" {
#endif

/* 1 if an AMD Radeon driver with ADLX is installed and answers. Loads the driver library,
 * which then stays loaded until AmdShutdown. */
int AmdAvailable(void);

/* Switches FreeSync off on every display that has it on and stores those displays' ids in
 * ids[0..returned count), at most maxIds. Returns -1 if ADLX is not usable.
 * *error gets the first failing ADLX result (0 if none). */
int AmdFreeSyncOff(unsigned long long* ids, int maxIds, int* error);

/* Switches FreeSync back on for the displays in ids[0..*count). On return ids[0..*count)
 * holds the displays still owed: not connected right now, or the driver refused.
 * Returns the number switched on, or -1 if ADLX is not usable. */
int AmdFreeSyncOn(unsigned long long* ids, int* count, int* error);

/* Closes ADLX and unloads the driver library. Any other call loads it again. */
void AmdShutdown(void);

#ifdef __cplusplus
}
#endif

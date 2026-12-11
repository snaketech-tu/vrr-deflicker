#!/bin/bash
# End-to-end test: runs VrrDeflicker.exe under Wine against test doubles of the NVIDIA and
# AMD driver DLLs (tests/mock_*.c) and checks what it did to them. The exe is built from the
# same sources with VRRDEFLICKER_TEST, which only adds the VRRDEFLICKER_TEST_* environment
# switches the scenarios use (the release build has none of them).
# Needs: wine64, xvfb, x86_64-w64-mingw32-gcc. Run from anywhere: bash tests/wine_test.sh
# ONLY="<numbers>" runs only those scenarios.
set -u
if [ -z "${DISPLAY:-}" ]; then exec xvfb-run -a bash "$0" "$@"; fi
cd "$(dirname "$0")/.."
ROOT=$PWD
WORK=${WORK:-$(mktemp -d)}
WINE=${WINE:-$(command -v wine64 || command -v wine || echo /usr/lib/wine/wine64)}
CC=x86_64-w64-mingw32-gcc
T=$ROOT/build/tests
FAILED=0

mkdir -p "$T"
$CC -std=c11 -O1 -Wall -Wextra -shared -o "$T/nvapi64.dll" tests/mock_nvapi.c || exit 1
$CC -std=c11 -O1 -Wall -Wextra -shared -o "$T/amdadlx64.dll" tests/mock_adlx.c || exit 1
$CC -std=c11 -O1 -Wall -Wextra -mwindows -o "$T/test_window.exe" tests/test_window.c || exit 1
DEFINES=-DVRRDEFLICKER_TEST OUT=build/test EXE=build/test/VrrDeflicker.exe sh build.sh >/dev/null || exit 1

# Wine wants a clean, complete environment (it crashes without USER, for one).
run() { env -i HOME="$WORK" USER=tester LOGNAME=tester PATH=/usr/bin:/bin DISPLAY="$DISPLAY" \
        XAUTHORITY="${XAUTHORITY:-}" WINEPREFIX="$WORK/prefix" WINEDEBUG=-all "$@"; }
wine() { run "$WINE" "$@"; }

kill_wine() { run "$(dirname "$WINE")/wineserver" -k 2>/dev/null || run wineserver -k 2>/dev/null; }

echo "== setting up Wine prefix in $WORK"
wine wineboot -i >/dev/null 2>&1
SYS32=$WORK/prefix/drive_c/windows/system32
APPDATA=$WORK/prefix/drive_c/users/tester/AppData/Roaming/VrrDeflicker
VT=$WORK/prefix/drive_c/vrrtest
BIN=$WORK/prefix/drive_c/bin
mkdir -p "$VT" "$BIN" "$APPDATA"
cp build/test/VrrDeflicker.exe "$BIN/"
for name in flickertest othertest tool searchhost; do cp "$T/test_window.exe" "$BIN/$name.exe"; done
LOG=$APPDATA/log.txt

check() {   # check "description" command...
    local what=$1; shift
    if "$@" >/dev/null 2>&1; then echo "  ok    $what"; else echo "  FAIL  $what"; FAILED=$((FAILED + 1)); fi
}
scenario() { [ -z "${ONLY:-}" ] || [[ " $ONLY " == *" $1 "* ]]; }   # ONLY="2 5" bash tests/wine_test.sh runs those scenarios
has() { grep -qF -- "$2" "$1"; }
hasnt() { ! grep -qF -- "$2" "$1" 2>/dev/null; }
count() { [ "$(grep -cF -- "$2" "$1" 2>/dev/null)" = "$3" ]; }
lines() { local n; n=$(grep -cF -- "$1" "$LOG" 2>/dev/null); echo "${n:-0}"; }   # how many log lines contain the text
wait_for_more() {   # wait_for_more "text" <count before>: until the log has more such lines, at most 20 s
    for _ in $(seq 100); do [ "$(lines "$1")" -gt "$2" ] && return 0; sleep 0.2; done
    echo "  FAIL  timed out waiting for \"$1\" in the log"; FAILED=$((FAILED + 1))
}
# The log outlives restarts within a scenario, so starting and stopping wait for a new line.
# The NVIDIA driver library is unloaded as soon as it is idle, unless a scenario says otherwise
# (the app keeps it for a minute; scenario 13 tests that).
tray_with() {   # tray_with [VARIABLE=value ...]: starts the tray app and waits until it is up
    local before; before=$(lines "started:")
    (cd "$BIN" && run VRRDEFLICKER_TEST_NVAPI_IDLE_MS=0 "$@" "$WINE" "C:\\bin\\VrrDeflicker.exe" &)
    wait_for_more "started:" "$before"; sleep 1
}
start_tray() { tray_with; }
stop_tray() {   # asks the tray app to exit and waits until it has (removing the tray icon takes Wine about 2 s)
    local before; before=$(lines "stopped after")
    (cd "$BIN" && wine "C:\\bin\\tool.exe" quit)
    wait_for_more "stopped after" "$before"; sleep 1
}
focus() { local exe=$1; shift; (cd "$BIN" && wine "C:\\bin\\$exe" "$@"); }   # focus program.exe <seconds | Nms> [fullscreen] (blocks)
settings() { printf '[settings]\r\nwelcomed=1\r\n%s\r\n' "$1" > "$APPDATA/settings.ini"; }
applist() { printf '%s\r\n' "$@" > "$APPDATA/apps.txt"; }
reset() { rm -f "$VT"/* "$LOG" "$APPDATA/apps.txt" "$APPDATA/settings.ini"; rm -f "$SYS32/nvapi64.dll" "$SYS32/amdadlx64.dll"; }
floor() { cat "$VT/nvfloor.txt" 2>/dev/null || echo 0; }   # the maximum frame interval the mock driver holds, us (0 = never set)
writes() { local n; n=$(grep -cF -- "interval=16750 us" "$VT/nvapi.log" 2>/dev/null); echo "${n:-0}"; }   # how often the 60 Hz floor was written
unloaded() { [ "$(grep -c Initialize "$VT/nvapi.log")" = "$(grep -c Unload "$VT/nvapi.log")" ]; }
loaded() { ! unloaded; }
hotkey() { (cd "$BIN" && wine "C:\\bin\\tool.exe" hotkey); }
displaychange() { (cd "$BIN" && wine "C:\\bin\\tool.exe" displaychange); }   # as Windows announces a mode change
resume() { (cd "$BIN" && wine "C:\\bin\\tool.exe" resume); }                 # as Windows announces waking from sleep
floor_near() { local f; f=$(floor); [ "$f" -ge "$1" ] && [ "$f" -le "$2" ]; }    # floor_near <low> <high> (us)

if scenario 1; then
echo "== 1. no NVIDIA or AMD driver: the list and the hotkey still work, and the app says why nothing is fixed"
reset; settings ""; applist flickertest.exe
tray_with VRRDEFLICKER_TEST_GPU=0000   # whatever adapter Wine makes up on this machine: an unknown vendor
check "started without a driver" has "$LOG" "nvidia 0 (refresh floor on), amd 0"
check "the version and Windows version are in the log" has "$LOG" "VRR De-Flickerer $(sed -n 's/.*VRR_VERSION_TEXT "\(.*\)"/\1/p' src/version.h) on Windows"
check "and the graphics cards" has "$LOG" "graphics card: "
focus flickertest.exe 3
check "the log says why nothing is done for a listed program" has "$LOG" "focus: flickertest.exe: listed, but no NVIDIA or AMD driver was found"
focus othertest.exe 6 &
sleep 2; hotkey; sleep 2
check "hotkey added the focused program to the list" has "$APPDATA/apps.txt" "othertest.exe"
check "and said that there is nothing to fix it with" has "$LOG" "notify: othertest.exe added, but no NVIDIA or AMD driver was found"
hotkey; sleep 2
wait
check "second hotkey removed it from the list" hasnt "$APPDATA/apps.txt" "othertest.exe"
printf 'flickertest.exe\r\nchrome.exe\r\nedited.exe\r\n' > "$APPDATA/apps.txt"; sleep 4
check "edit to apps.txt was picked up without a restart" has "$LOG" "app list reloaded, 3 programs"
check "default hotkey was written to the settings" has "$APPDATA/settings.ini" "hotkey=Ctrl+Alt+Shift+V"
(cd "$BIN" && wine "C:\\bin\\VrrDeflicker.exe"); sleep 2
check "starting it again opens the running one's control panel" has "$LOG" "started again: opening the control panel"
check "and starts no second copy" count "$LOG" "started: " 1
(cd "$BIN" && wine "C:\\bin\\tool.exe" key 27); sleep 1
stop_tray
check "clean exit, with what the run cost" has "$LOG" "stopped after"
fi

if scenario 2; then
echo "== 2. NVIDIA: refresh floor while a listed program has focus"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
check "started and found the driver" has "$LOG" "nvidia 1 (refresh floor on), amd 0"
check "what the driver says about the display is in the log" has "$LOG" "(id 80061082, refresh rate unknown, 60 Hz assumed): adaptive sync on, at most 20833 us between refreshes"
check "driver library is not kept loaded while nothing is held" unloaded
focus flickertest.exe 6 &
sleep 2.5
check "the floor went on: one 60 Hz frame (plus 0.5 %) at most between refreshes" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=16750 us, revision 2)"
check "owed display recorded on disk while held" has "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
check "the log says what is being done for the program" has "$LOG" "focus: flickertest.exe: refresh rate held steady"
check "the log has what the driver read back" has "$LOG" "the driver reads 16750 us (before: 20833 us)"
check "the floor is on the monitor the program is on" has "$LOG" 'refresh floor on for 1 display(s) (\\.\DISPLAY1)'
check "settings are written in one piece, nothing left beside them" [ ! -e "$APPDATA/settings.ini.new" ]
sleep 2.5
check "a held floor is not written again and again" [ "$(writes)" = 1 ]
wait; sleep 3
check "the display's own interval was noted before the floor went on" has "$APPDATA/settings.ini" "nvidiaOwnInterval=2147881090:20833"
check "the floor came off after the program lost focus: the display's own interval was written back" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=20833 us, revision 2)"
check "and the driver confirms it" has "$LOG" "(back to its own 20833 us between refreshes): done, code 0; the driver reads 20833 us"
check "nothing owed any more" hasnt "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
check "driver library released again after the hold" unloaded
before=$(writes)
focus flickertest.exe 600ms; sleep 0.5
check "a 0.6 s visit is caught through the focus event, not the slow timer" [ "$(writes)" -gt "$before" ]
sleep 3
before=$(writes)
focus othertest.exe 3
check "a program that is not listed leaves the display alone" [ "$(writes)" = "$before" ]
focus othertest.exe 8 &
sleep 2; hotkey; sleep 2
check "hotkey added the focused program to the list" has "$APPDATA/apps.txt" "othertest.exe"
check "and the floor went on for it at once" [ "$(writes)" -gt "$before" ]
check "its status says so" has "$LOG" "focus: othertest.exe: refresh rate held steady"
check "and so does the notification" has "$LOG" "notify: othertest.exe added. Its flicker is reduced while it has focus."
hotkey; sleep 3
check "second hotkey removed it from the list" hasnt "$APPDATA/apps.txt" "othertest.exe"
check "and the floor came off although the program still has focus" [ "$(floor)" = "20833" ]
wait
focus flickertest.exe 6 &
sleep 3
check "holding again" [ "$(floor)" = "16750" ]
stop_tray
wait
check "exit while holding gives the display its own range back" [ "$(floor)" = "20833" ]
check "G-SYNC itself was never switched off" hasnt "$VT/nvapi.log" "off=1"
check "driver library released at exit" unloaded
fi

if scenario 3; then
echo "== 3. NVIDIA: killed while holding the floor, next start repairs it"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 4 &
sleep 2
check "holding" [ "$(floor)" = "16750" ]
kill_wine; wait; sleep 2
check "still held after the kill" [ "$(floor)" = "16750" ]
start_tray
check "restart noticed the leftover" has "$LOG" "previous run ended while holding the refresh floor"
check "the display has its own range back" [ "$(floor)" = "20833" ]
stop_tray
fi

if scenario 4; then
echo "== 4. NVIDIA: older drivers, a driver that turns short intervals down, G-SYNC off, the fix switched off"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with MOCK_NV_SYNC_REVISION_1=1
focus flickertest.exe 3
check "fell back to revision 1 of the struct (microseconds only)" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=16750 us, revision 1)"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with MOCK_NV_NO_DISPLAY_API=1
focus flickertest.exe 3; sleep 1
check "no display control in the driver: said so once" count "$LOG" "has no per-display adaptive sync control" 1
check "and the driver counts as not usable" has "$LOG" "nvidia 0 ("
check "the status says the driver is too old" has "$LOG" "focus: flickertest.exe: listed, but the NVIDIA driver is too old"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with MOCK_NV_FLOOR_MIN_US=18000
focus flickertest.exe 3
check "the shortest interval was turned down" has "$VT/nvapi.log" "interval=16750 us, revision 2) -> refused"
check "so was the next" has "$VT/nvapi.log" "interval=17167 us, revision 2) -> refused"
check "the third was taken" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=18334 us, revision 2)"
check "and noted in the log" has "$LOG" "at most 18334 us between refreshes (54.5 Hz), revision 2: done"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
printf 0 > "$VT/nvsync.txt"
start_tray
focus flickertest.exe 3
check "G-SYNC off on the display: no floor" has "$LOG" "not in G-SYNC mode, nothing to hold"
check "and the display was not touched" hasnt "$VT/nvapi.log" "SetAdaptiveSyncData"
check "the status says why" has "$LOG" "focus: flickertest.exe: listed, but no display is in VRR mode"
check "and the log notes that G-SYNC is off everywhere" has "$LOG" "nvidia: no display is in G-SYNC mode"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "nvidiaFloor=0"; applist flickertest.exe
start_tray
focus flickertest.exe 3
check "fix switched off in the menu: the display is not touched" hasnt "$VT/nvapi.log" "SetAdaptiveSyncData"
check "and the status says so" has "$LOG" "focus: flickertest.exe: listed, but the fix is switched off"
stop_tray
fi

if scenario 5; then
echo "== 5. NVIDIA: the driver drops the floor while it is held"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 13 &
sleep 2
check "holding" [ "$(floor)" = "16750" ]
rm -f "$VT/nvfloor.txt"   # what a driver that forgot it would report
sleep 8                   # it is checked every 5 seconds
check "noticed" has "$LOG" "reads 20833 us between refreshes instead of 16750 us; the driver dropped the floor"
check "and set it again" [ "$(floor)" = "16750" ]
check "in the log" has "$LOG" "refresh floor set again on"
wait
stop_tray
fi

if scenario 6; then
echo "== 6. NVIDIA: a floor left on the display without a note of the display's own interval"
reset; cp "$T/nvapi64.dll" "$SYS32/"
printf 16750 > "$VT/nvfloor.txt"   # the driver ignores a request for "the default", so only the noted interval takes it off
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 3; sleep 4
check "the leftover floor is not taken for the display's own interval" hasnt "$APPDATA/settings.ini" "2147881090:16750"
check "without the display's own interval the log says the floor stayed" has "$LOG" "the display's own value is not known and the driver kept the floor"
stop_tray
settings "nvidiaOwnInterval=2147881090:20833"
start_tray
focus flickertest.exe 3; sleep 4
check "with the interval known, the leftover floor comes off" [ "$(floor)" = "20833" ]
stop_tray
fi

if scenario 7; then
echo "== 7. AMD: FreeSync held off while a listed program has focus"
reset; cp "$T/amdadlx64.dll" "$SYS32/"
settings $'amd=1\r\nhotkey=Shift+V'; applist flickertest.exe
start_tray
check "started and found the driver" has "$LOG" "nvidia 0 (refresh floor on), amd 1 (FreeSync switch on)"
check "unusable hotkey setting is reported and replaced" has "$LOG" "\"Shift+V\" is not a usable hotkey"
focus flickertest.exe 300ms; sleep 4
check "a visit shorter than the delay does not touch FreeSync" hasnt "$VT/adlx.log" "SetEnabled"
focus flickertest.exe 4
check "FreeSync switched off on the FreeSync display" has "$VT/adlx.log" "SetEnabled(1001, 0)"
check "display without FreeSync left alone" hasnt "$VT/adlx.log" "SetEnabled(1002"
check "owed display recorded on disk while held" has "$APPDATA/settings.ini" "amdOff=1001"
check "the log says what is being done for the program" has "$LOG" "focus: flickertest.exe: FreeSync held off"
sleep 5
check "FreeSync switched back on after focus left" has "$VT/adlx.log" "SetEnabled(1001, 1)"
check "nothing owed any more" hasnt "$APPDATA/settings.ini" "amdOff=1001"
focus flickertest.exe 3
stop_tray
check "exit while holding gives FreeSync back" count "$VT/adlx.log" "SetEnabled(1001, 1)" 2
check "no ADLX objects leaked" has "$VT/adlx.log" "leaked objects: 0"
echo "-- the fix is opt-in"
reset; cp "$T/amdadlx64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
check "driver found, fix not switched on" has "$LOG" "amd 1 (FreeSync switch off)"
check "the driver library is closed again while the fix is not in use" has "$VT/adlx.log" "ADLXTerminate"
focus flickertest.exe 4
check "FreeSync is not touched" hasnt "$VT/adlx.log" "SetEnabled"
check "and the status says so" has "$LOG" "focus: flickertest.exe: listed, but the fix is switched off"
stop_tray
fi

if scenario 8; then
echo "== 8. AMD: killed while holding FreeSync off, next start repairs it"
reset; cp "$T/amdadlx64.dll" "$SYS32/"
settings "amd=1"; applist flickertest.exe
start_tray
focus flickertest.exe 3
check "holding" has "$VT/adlx_state.txt" "0"
kill_wine; sleep 2
check "still off after the kill" has "$VT/adlx_state.txt" "0"
start_tray
check "restart noticed the leftover" has "$LOG" "previous run ended while holding FreeSync off"
check "FreeSync is back on" has "$VT/adlx_state.txt" "1"
stop_tray
fi

if scenario 9; then
echo "== 9. AMD: old driver that turns down the current SDK version"
reset; cp "$T/amdadlx64.dll" "$SYS32/"
settings "amd=1"; applist flickertest.exe
tray_with MOCK_ADLX_MIN_VERSION_FAIL=1
focus flickertest.exe 3
check "fell back to the first SDK version" has "$VT/adlx.log" "ADLXInitialize(first)"
check "and still switched FreeSync off" has "$VT/adlx.log" "SetEnabled(1001, 0)"
stop_tray
fi

if scenario 10; then
echo "== 10. both drivers (a laptop with two graphics chips): each looks after its own displays"
reset; cp "$T/nvapi64.dll" "$T/amdadlx64.dll" "$SYS32/"
settings "amd=1"; applist flickertest.exe
start_tray
focus flickertest.exe 5 &
sleep 3
check "the NVIDIA display holds the floor" [ "$(floor)" = "16750" ]
check "the AMD display has FreeSync off" has "$VT/adlx_state.txt" "0"
check "the status names both" has "$LOG" "focus: flickertest.exe: refresh rate held steady, FreeSync held off"
wait; sleep 5
check "the floor came off" [ "$(floor)" = "20833" ]
check "FreeSync is back on" has "$VT/adlx_state.txt" "1"
stop_tray
fi

if scenario 11; then
echo "== 11. NVIDIA: a floor per program"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist "flickertest.exe 55" othertest.exe
start_tray
focus flickertest.exe 5 &
sleep 2.5
check "a program with its own floor of 55 Hz gets that" has "$VT/nvapi.log" "SetAdaptiveSyncData(80061082, off=0, interval=18182 us, revision 2)"
check "its status names the floor" has "$LOG" "focus: flickertest.exe: refresh rate kept at 55 Hz or more"
focus othertest.exe 5   # takes the focus while the first program still runs
wait
check "the next program wants a steady rate" has "$VT/nvapi.log" "interval=16750 us"
sleep 3
changed=$(grep -n "interval=16750 us" "$VT/nvapi.log" | head -1 | cut -d: -f1)
released=$(grep -n "interval=20833 us" "$VT/nvapi.log" | head -1 | cut -d: -f1)
check "the floor changed straight from one to the other, without a release in between" [ "${changed:-99}" -lt "${released:-0}" ]
focus flickertest.exe 8 &
sleep 2
printf 'flickertest.exe 50\r\nothertest.exe\r\n' > "$APPDATA/apps.txt"; sleep 4
check "a floor changed while the program has focus is applied at once" has "$VT/nvapi.log" "interval=20000 us"
wait
stop_tray
check "the display has its own range back" [ "$(floor)" = "20833" ]
echo "-- games: a display that goes down to 24 Hz by itself (60 Hz assumed as its full rate)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist "flickertest.exe strong"
tray_with MOCK_NV_OWN_US=41667
focus flickertest.exe 3
check "\"strong\" holds three quarters of the full rate: 45 Hz" has "$VT/nvapi.log" "interval=22223 us"
focus othertest.exe 8 fullscreen &
sleep 2; hotkey; sleep 2
check "a program added while it runs fullscreen is taken for a game" has "$APPDATA/apps.txt" "othertest.exe game"
check "and gets half the full rate as its floor: 30 Hz" has "$VT/nvapi.log" "interval=33334 us"
check "the notification says what was chosen" has "$LOG" "notify: othertest.exe added as a game: while it has focus the refresh rate never drops below 30 Hz"
check "the list file explains the range of this display" has "$APPDATA/apps.txt" "between 25 and 60"
wait
stop_tray
check "the display has its own range back" [ "$(floor)" = "41667" ]
echo "-- games: a display whose range is too narrow for a game floor (48 to 60 Hz)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus othertest.exe 6 fullscreen &
sleep 2; hotkey; sleep 2
check "a fullscreen program is added" has "$APPDATA/apps.txt" "othertest.exe"
check "but with a steady rate, because a game floor would change nothing here" hasnt "$APPDATA/apps.txt" "othertest.exe game"
wait
stop_tray
fi

if scenario 12; then
echo "== 12. NVIDIA: the frame doubling driver setting (\"Reduce flicker in games near 60 fps\")"
# Wine's emulated display adapter has vendor id 0000; the app is told to take it for NVIDIA's.
CLASSKEY='HKLM\System\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\0000'
value() { wine reg query "$CLASSKEY" /v vrrFrameSplitBehavior 2>/dev/null | tr -d '\r' | awk '/vrrFrameSplitBehavior/ {print $3}'; }
lfc_cmd() { (cd "$BIN" && wine "C:\\bin\\tool.exe" command 104); }   # the switch in the control panel
helper_done() { local before=$1; wait_for_more "driver setting: helper finished" "$before"; sleep 1; }
reset; cp "$T/nvapi64.dll" "$SYS32/"
wine reg delete "$CLASSKEY" /v vrrFrameSplitBehavior /f >/dev/null 2>&1
settings ""; applist chrome.exe "flickertest.exe 55"
tray_with VRRDEFLICKER_TEST_VENDOR=0000 VRRDEFLICKER_TEST_ANSWER=no
check "the adapter and its driver version are in the log" has "$LOG" "frame doubling setting absent (the driver's own)"
lfc_cmd; sleep 2
check "the menu item explains first, with what happens to the screen" has "$LOG" "all screens go black for a few seconds"
check "answering no changes nothing" [ -z "$(value)" ]
check "and starts no helper" hasnt "$LOG" "helper started"
stop_tray

tray_with VRRDEFLICKER_TEST_VENDOR=0000 VRRDEFLICKER_TEST_ANSWER=yes
n=$(lines "driver setting: helper finished"); lfc_cmd; helper_done "$n"
check "the helper ran with administrator rights" has "$LOG" "helper started with administrator rights: --lfc-set 80010055"
check "it wrote the value" [ "$(value)" = "0x80010055" ]
check "and restarted the driver, or said a restart of Windows is needed" grep -qE "helper: .*driver restart (done|not possible)" "$LOG"
check "the app knows the setting is wanted, and that there was none before" grep -q "lfcFix=1" "$APPDATA/settings.ini"
check "the value before is noted for the undo" has "$APPDATA/settings.ini" "lfcBefore=none"
check "a program with a floor was offered to be taken off the list" has "$LOG" "flickertest.exe (never below 55 Hz)"
check "and was, after a yes" hasnt "$APPDATA/apps.txt" "flickertest.exe"
check "a program without a floor stays" has "$APPDATA/apps.txt" "chrome.exe"
focus othertest.exe 5 fullscreen &
sleep 2; hotkey; sleep 2
check "the hotkey does not add a game while the setting covers games" hasnt "$APPDATA/apps.txt" "othertest.exe"
check "and says why" has "$LOG" "othertest.exe was not added"
wait
stop_tray

echo "-- a driver update removed the value"
wine reg delete "$CLASSKEY" /v vrrFrameSplitBehavior /f >/dev/null 2>&1
tray_with VRRDEFLICKER_TEST_VENDOR=0000 VRRDEFLICKER_TEST_ANSWER=no
check "noticed, and offered to set it again" count "$LOG" "that reset \"Reduce flicker in games near 60 fps\"" 1
stop_tray
tray_with VRRDEFLICKER_TEST_VENDOR=0000 VRRDEFLICKER_TEST_ANSWER=no
check "but only once for that driver version" count "$LOG" "that reset \"Reduce flicker in games near 60 fps\"" 1
stop_tray

echo "-- undo puts back what was there before"
# (Wine rebuilds the adapter's key when its desktop starts, so values go in after the start.)
settings ""; applist chrome.exe
tray_with VRRDEFLICKER_TEST_VENDOR=0000 VRRDEFLICKER_TEST_ANSWER=yes
wine reg add "$CLASSKEY" /v vrrFrameSplitBehavior /t REG_DWORD /d 2147483698 /f >/dev/null 2>&1
n=$(lines "driver setting: helper finished"); lfc_cmd; helper_done "$n"
check "set over someone's own value" [ "$(value)" = "0x80010055" ]
check "which is noted" has "$APPDATA/settings.ini" "lfcBefore=80000032"
n=$(lines "driver setting: helper finished"); lfc_cmd; helper_done "$n"
check "the undo asked first" has "$LOG" "Go back to the NVIDIA driver's own frame doubling?"
check "and wrote the earlier value back" [ "$(value)" = "0x80000032" ]
check "the setting is no longer wanted" grep -q "lfcFix=0" "$APPDATA/settings.ini"
stop_tray
wine reg delete "$CLASSKEY" /v vrrFrameSplitBehavior /f >/dev/null 2>&1
settings "lfcFix=1"; applist chrome.exe
tray_with VRRDEFLICKER_TEST_VENDOR=0000 VRRDEFLICKER_TEST_ANSWER=yes
wine reg add "$CLASSKEY" /v vrrFrameSplitBehavior /t REG_DWORD /d 2147549269 /f >/dev/null 2>&1
sleep 1
n=$(lines "driver setting: helper finished"); lfc_cmd; helper_done "$n"
check "undo of a value set before the app noted one: deleted, back to the driver's own" [ -z "$(value)" ]
stop_tray
fi

if scenario 13; then
echo "== 13. other hardware: the app says precisely why nothing can be fixed"
reset; settings ""; applist flickertest.exe
tray_with VRRDEFLICKER_TEST_GPU=8086
focus flickertest.exe 3
check "Intel graphics only" has "$LOG" "focus: flickertest.exe: listed, but only Intel graphics were found"
check "the card is in the log by vendor" has "$LOG" "(Intel, driver "
stop_tray
reset; settings ""; applist flickertest.exe
tray_with VRRDEFLICKER_TEST_GPU=10DE
focus flickertest.exe 3
check "an NVIDIA card without NVIDIA's driver" has "$LOG" "focus: flickertest.exe: listed, but the NVIDIA driver is not installed"
stop_tray
reset; settings ""; applist flickertest.exe
tray_with VRRDEFLICKER_TEST_GPU=1002
focus flickertest.exe 3
check "an AMD card whose driver has no ADLX" has "$LOG" "focus: flickertest.exe: listed, but the AMD driver is too old or not installed"
check "the log says the card drives a display" has "$LOG" "(AMD, driver "
check "matched against Windows' display list" has "$LOG" ", drives a display)"
stop_tray
reset; settings ""; applist flickertest.exe
tray_with VRRDEFLICKER_TEST_GPU=1002 VRRDEFLICKER_TEST_GPU_IDLE=1
focus flickertest.exe 3
check "AMD graphics with no display connected (a Ryzen CPU's): not taken for an AMD card" hasnt "$LOG" "the AMD driver is too old"
check "so the general reason is given" has "$LOG" "focus: flickertest.exe: listed, but no NVIDIA or AMD driver was found"
check "and the log says no display is connected to it" has "$LOG" ", no display connected)"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with MOCK_NV_NO_DISPLAYS=1
focus flickertest.exe 3
check "a laptop whose screen is not on the NVIDIA card: noted" has "$LOG" "nvidia: no display is connected to an NVIDIA card"
check "and the status says so" has "$LOG" "focus: flickertest.exe: listed, but no display is connected to the NVIDIA card"
check "and nothing was written to the driver" hasnt "$VT/nvapi.log" "SetAdaptiveSyncData"
stop_tray
fi

if scenario 14; then
echo "== 14. NVIDIA: the driver library stays loaded for a while after use, not loaded anew for every visit"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
tray_with VRRDEFLICKER_TEST_NVAPI_IDLE_MS=6000
focus flickertest.exe 2; sleep 3
check "the floor came off" [ "$(floor)" = "20833" ]
check "but the driver library is still loaded" loaded
focus flickertest.exe 2; sleep 3
check "the next visit did not load and start the driver again" count "$VT/nvapi.log" "Initialize" 1
sleep 14
check "unloaded once nothing used it for a while" unloaded
stop_tray
fi

if scenario 15; then
echo "== 15. NVIDIA: what a display is owed is given back when the displays change or the PC wakes up"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 3 &
sleep 2
check "holding" [ "$(floor)" = "16750" ]
printf 0 > "$VT/nvsync.txt"   # G-SYNC switched off while the floor is held
wait; sleep 3
check "with G-SYNC off the floor cannot come off: the display is still owed" has "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
printf 1 > "$VT/nvsync.txt"
displaychange; sleep 2
check "after the display change it came off" [ "$(floor)" = "20833" ]
check "and nothing is owed any more" hasnt "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
focus flickertest.exe 3 &
sleep 2
printf 0 > "$VT/nvsync.txt"
wait; sleep 3
check "owed again" has "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
printf 1 > "$VT/nvsync.txt"
resume; sleep 2
check "waking from sleep is noticed" has "$LOG" "resumed from sleep"
check "and the floor came off then" [ "$(floor)" = "20833" ]
echo "-- G-SYNC switched on while a listed program has focus"
printf 0 > "$VT/nvsync.txt"
focus flickertest.exe 8 &
sleep 2
check "G-SYNC off: nothing held" [ "$(floor)" = "20833" ]
printf 1 > "$VT/nvsync.txt"
displaychange; sleep 2
check "G-SYNC on: the floor goes on without a focus change" [ "$(floor)" = "16750" ]
wait
stop_tray
check "and comes off at exit" [ "$(floor)" = "20833" ]
fi

if scenario 16; then
echo "== 16. NVIDIA: a driver that does not answer at first (at logon, or while it restarts)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
printf x > "$VT/nvinitfail.txt"
start_tray
check "the driver did not start" has "$LOG" "NvAPI_Initialize returned -1"
check "so there is no fix for now" has "$LOG" "nvidia 0 ("
rm -f "$VT/nvinitfail.txt"
sleep 19   # asked again 10 seconds after the start, on the next 5 second tick
check "it was asked again later and answers" has "$LOG" "nvidia: the driver answers again"
focus flickertest.exe 3
check "and the floor works" has "$VT/nvapi.log" "interval=16750 us"
stop_tray
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
printf x > "$VT/nvinitfail.txt"
start_tray
rm -f "$VT/nvinitfail.txt"
displaychange; sleep 2
check "a display change (as when the driver restarts) asks at once" has "$LOG" "nvidia: the driver answers"
stop_tray
fi

if scenario 17; then
echo "== 17. NVIDIA: a display that keeps refusing the floor is not asked forever"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings ""; applist flickertest.exe
start_tray
focus flickertest.exe 40 &
sleep 2
check "holding" [ "$(floor)" = "16750" ]
printf x > "$VT/nvrefuse.txt"; rm -f "$VT/nvfloor.txt"   # the driver dropped the floor and refuses it now
sleep 25
check "it tried to put the floor back" has "$LOG" "the driver dropped the floor"
check "and gave up after three tries" has "$LOG" "did not take the floor back 3 times in a row"
n=$(lines "the driver dropped the floor")
sleep 8
check "it does not keep trying" [ "$(lines "the driver dropped the floor")" = "$n" ]
rm -f "$VT/nvrefuse.txt"
wait; sleep 3
check "the display is still given its own range back" [ "$(floor)" = "20833" ]
stop_tray
fi

if scenario 18; then
echo "== 18. NVIDIA: a noted range the display no longer has (changed with CRU, or another monitor)"
reset; cp "$T/nvapi64.dll" "$SYS32/"
printf 16750 > "$VT/nvfloor.txt"
settings $'nvidiaFloorHeld=2147881090\r\nnvidiaOwnInterval=2147881090:33334'; applist flickertest.exe
start_tray
check "the noted interval was refused" has "$LOG" "no longer accepts its noted 33334 us"
check "the longest one the driver accepts was found" grep -qE "it accepts at most 208(2[3-9]|3[0-5]) us" "$LOG"
check "and the floor came off" floor_near 20823 20835
check "nothing owed any more" hasnt "$APPDATA/settings.ini" "nvidiaFloorHeld=2147881090"
stop_tray
echo "-- a display seen without a floor of ours replaces a stale note"
reset; cp "$T/nvapi64.dll" "$SYS32/"
settings "nvidiaOwnInterval=2147881090:33334"; applist flickertest.exe
start_tray
check "the note now has what the display reports" has "$APPDATA/settings.ini" "nvidiaOwnInterval=2147881090:20833"
stop_tray
fi

if scenario 19; then
echo "== 19. the panel offers the program the user was in, also when none took focus since the start"
reset; settings ""; applist flickertest.exe
focus othertest.exe 25 once &   # the program the user was in (does not take the focus back)
sleep 3
focus searchhost.exe 25 &       # then a window of Windows itself (search) took the focus: not a program to list
sleep 4
start_tray
check "no program had focus since the start" hasnt "$LOG" "othertest.exe"
(cd "$BIN" && wine "C:\\bin\\tool.exe" menu); sleep 2
check "opening the panel offers the topmost program window" has "$LOG" "panel: no program had focus since the start; offering othertest.exe"
(cd "$BIN" && wine "C:\\bin\\tool.exe" command 100); sleep 2
check "and one click adds it" has "$APPDATA/apps.txt" "othertest.exe"
(cd "$BIN" && wine "C:\\bin\\tool.exe" key 27); sleep 1
stop_tray
wait
fi

kill_wine
echo
if [ $FAILED -eq 0 ]; then echo "all end-to-end checks passed"; else echo "$FAILED check(s) FAILED (work dir kept: $WORK)"; exit 1; fi

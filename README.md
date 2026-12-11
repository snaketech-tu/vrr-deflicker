<p align="center">
  <img src="res/icon-preview.png" width="128" alt="VRR De-Flickerer icon">
</p>

<h1 align="center">VRR De-Flickerer</h1>

<p align="center">
  <a href="https://github.com/snaketech-tu/vrr-deflicker/releases/latest"><b>Download</b></a> ·
  <a href="#quick-start">Quick start</a> ·
  <a href="#status">Status</a> ·
  <a href="#troubleshooting">Troubleshooting</a> ·
  <a href="CHANGELOG.md">Changelog</a>
</p>

<p align="center">
  <a href="https://github.com/snaketech-tu/vrr-deflicker/actions/workflows/ci.yml"><img src="https://github.com/snaketech-tu/vrr-deflicker/actions/workflows/ci.yml/badge.svg" alt="CI"></a>
  <a href="https://github.com/snaketech-tu/vrr-deflicker/releases/latest"><img src="https://img.shields.io/github/v/release/snaketech-tu/vrr-deflicker" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-Apache--2.0-blue" alt="License: Apache 2.0"></a>
</p>

A small Windows tray app that reduces the brightness flicker G-SYNC and FreeSync monitors
show while the program in front draws at a low or unsteady frame rate: browsers, Electron
apps such as Discord or VS Code, launchers, and games with uneven frame times.

One small exe (under 500 KB), no installer, no dependencies. It sleeps until the focused
window changes, and nothing is injected into other programs, so anti-cheat and overlays are
not affected.

## Status

| Fix | GPU | State |
| --- | --- | --- |
| Refresh floor for listed programs | NVIDIA | **Works.** Confirmed on an RTX 5070 Ti with a 165 Hz OLED. |
| Per-program floors for games (half or three quarters of the full rate) | NVIDIA | Experimental. Built on the same driver call as above, not yet checked by eye on hardware. |
| Reduce flicker in games near 60 fps | NVIDIA | **Experimental.** Opt-in. Tested only against an emulated adapter, not yet on real hardware. |
| FreeSync switch for listed programs | AMD | **Experimental.** Opt-in. Tested only against a mock driver, not yet on AMD hardware. |

Reports from other GPUs and monitors are very welcome, in particular from AMD owners: please
open an issue with your GPU, monitor, driver version and the app's log (control panel, *Open log*).

## Requirements

- Windows 10 or 11, 64-bit.
- An NVIDIA GPU with a G-SYNC or G-SYNC Compatible display, or an AMD GPU with a FreeSync
  display, with G-SYNC or FreeSync switched on in the driver.
- No administrator rights, except for the one opt-in step that changes a driver setting
  (see [Games near 60 fps](#games-near-60-fps-nvidia-experimental)).

### Which hardware it works with

The app checks what the PC has when it starts and again whenever the displays change, so a
driver installed or updated while it runs is picked up without a restart. When something
is missing, the control panel says what, and what to do about it.

| Your PC | What happens |
| --- | --- |
| **NVIDIA card**, current driver, G-SYNC on | The refresh floor works. On by default. |
| NVIDIA card, **G-SYNC off** or a display without VRR | Nothing to fix: without VRR there is no VRR flicker. The panel says how to switch G-SYNC on. Displays without VRR are never touched. |
| NVIDIA card, **driver missing or very old** | The panel says so: install the current driver from nvidia.com. The app needs a driver with per-display adaptive sync control (`NvAPI_DISP_SetAdaptiveSyncData`). |
| **Laptop** with NVIDIA and integrated graphics | Works on displays the NVIDIA card drives: usually external monitors on ports wired to it, or the built-in screen when the laptop can switch it to the NVIDIA card (MUX switch, Advanced Optimus). A screen on the integrated graphics is not reachable, and the panel says so. |
| **AMD card** with a display connected, current AMD Software: Adrenalin Edition | The FreeSync switch, opt-in and experimental. Needs the driver's ADLX interface (`amdadlx64.dll`), which older drivers do not have; the panel says so if it is missing. |
| **Intel graphics** only | Not supported: Intel has no public interface for this. The panel says so. |
| **Graphics built into the CPU** (Ryzen, Intel) next to a graphics card | Ignored while no display is connected to them, and when switched off in Device Manager or the BIOS. |
| **Several monitors** | NVIDIA: the floor goes only on the display the listed program is on, worked out from that display's own refresh rate and VRR range, and moves with the program. The other displays keep VRR. The panel shows the numbers of the display the program you were just in is on. AMD: FreeSync is switched on every FreeSync display, because AMD's interface gives no reliable way to tell which display shows which window. |
| **Display scaling** (125 %, 150 %, 200 % ...) | The panel and dialogs are sharp at any scaling and follow a monitor's scaling when moved to it. |

## Why the flicker happens

With variable refresh rate (VRR) the monitor refreshes whenever the focused program
delivers a frame. A program that draws at 20 to 50 fps, or in bursts, drags the panel's
refresh rate down and makes it jump around. Many panels, OLED and VA in particular, change
brightness slightly with refresh rate, and those jumps are the flicker.

## Quick start

1. Download `VrrDeflicker.exe` from the [latest release](https://github.com/snaketech-tu/vrr-deflicker/releases/latest), or build it
   yourself (see [Building](#building)), and run it. It lives in the system tray, next to the
   clock. Windows SmartScreen may warn about an unknown publisher because the exe is not
   signed: choose *More info*, then *Run anyway*. Each release lists the file's SHA-256
   (`VrrDeflicker.exe.sha256`); `Get-FileHash VrrDeflicker.exe` in PowerShell shows yours.
   Put the exe somewhere it can stay, for example `C:\Tools`, before you tick *Start with
   Windows* (the app updates the entry by itself if you move it and start it again).
2. Click into the flickering program or game and press **Ctrl+Alt+Shift+V** to add it to the
   list. Press it again to remove it. A few common programs are listed from the start.
3. **NVIDIA:** that is all. While a listed program has focus, the app keeps the display's
   refresh rate from dropping. G-SYNC stays on and the screen does not blank. A desktop
   program is held at the full rate. A game you add while it runs full screen keeps VRR and
   is only stopped from dropping below half the full rate (see
   [How far the rate may drop](#how-far-the-rate-may-drop-nvidia)).
4. **AMD (experimental):** click the tray icon to open the control panel and switch on *Reduce flicker for
   listed programs*. FreeSync is then switched off while a listed program has focus.
5. **NVIDIA, games around 50 to 60 fps (experimental):** if a game flickers there, open the control panel
   and switch on *Reduce flicker in games near 60 fps*. It explains what it changes, when it helps and
   what it costs, and asks first (see [Games near 60 fps](#games-near-60-fps-nvidia-experimental)).

Hover over the tray icon to see what the app is doing for the program in front, or click it for
the control panel. Can't find the icon? Windows may have tucked it behind the arrow next to the
clock. Starting the exe again also opens the control panel.

## How it fixes it

| | NVIDIA: refresh floor | AMD: FreeSync switch |
| --- | --- | --- |
| **What it does** | Shortens the longest time the driver waits between two refreshes (its *maximum frame interval*, which normally comes from the monitor's lowest VRR rate). Set to one refresh period, the panel refreshes at a constant rate however unevenly the program draws. Set to two, it can no longer drop below half its full rate. | Turns FreeSync off on the display, and back on afterwards. |
| **When** | At once when a listed program takes focus. Taken back 1.5 seconds after it loses focus. | 0.7 seconds after a listed program takes focus. Back on 3 seconds after it loses focus. |
| **Screen** | No blanking. G-SYNC stays on, so this is not a mode change. | May blank briefly at each switch, which is why it is opt-in. |
| **Needs** | A G-SYNC or G-SYNC Compatible display with G-SYNC switched on. | A FreeSync display with FreeSync switched on. |
| **Status** | Confirmed on an RTX 5070 Ti with a 165 Hz OLED. | Tested against a mock driver only, not yet on AMD hardware. |

Both fixes act on the display, so they do not depend on how a program draws and need no
restart of the program. The steady floor and the FreeSync switch cost the same thing: no VRR
on that display while a listed program has focus. Everything that is not on the list keeps
VRR, and on NVIDIA a listed game can keep most of it.

**Why a floor and not G-SYNC off:** switching G-SYNC off and on is a mode change, and the
monitor blanks for a moment each time. The maximum frame interval is a timing limit the
driver applies to every frame, the same limit it uses itself when it holds a panel at a
constant rate, so changing it does not touch the mode. A steady floor is the display's own
refresh rate (165 Hz on a 165 Hz monitor, held at 164.2 Hz to stay clear of rounding).

### How far the rate may drop (NVIDIA)

Holding the rate steady removes the flicker completely, and with it VRR. That is right for a
browser or a chat program and wrong for a game, so each listed program has its own setting.
The control panel offers three, with the numbers worked out for your display. On a 165 Hz
monitor whose VRR range starts at 48 Hz they read:

| Choice | While the program has focus | Meant for |
| --- | --- | --- |
| **Steady 165 Hz** | The display stays at its full rate. No flicker, no VRR. | Desktop programs. The default. |
| **Never below 82 Hz** (half the full rate) | The rate moves freely between 82 and 165 Hz. A loading screen at 10 fps can no longer pull the panel down to 48 Hz, and because the range still spans a factor of two, the driver can show any lower frame rate by repeating frames. | Games. The default for a program you add while it runs full screen. |
| **Never below 124 Hz** (three quarters) | Less room for the rate to move, so less flicker. VRR only helps above 124 fps: the range no longer spans a factor of two, so a game running between 82 and 124 fps fits neither once nor twice and is paced as on a display without VRR, which can stutter. The panel says so. | Games that still flicker with the choice above, and mostly run above the floor. |

The control panel names the lowest rate your display goes to by itself, so you can see how much room
there is. A choice that would change nothing on your display, because it does not go that low
anyway, is left out. For any other value, write the number of Hz after the program's name in
the program list, for example `mygame.exe 100`. The top of that file says which numbers make
sense on your display, and up to which one VRR keeps working for every frame rate (half the
full rate; above it the same stutter as with three quarters applies). A number below the
display's own minimum or above its full rate is brought back into that range.

A floor below the full rate moves the frame doubling described in
[Games near 60 fps](#games-near-60-fps-nvidia-experimental) up to the floor: a game hovering
right at the floor's rate keeps switching between one and two refreshes per frame there. If
that shows, pick the steady rate for that game, or keep its frame rate clear of the floor.

Only the steady floor is confirmed on real hardware so far. How much flicker is left between
half and full rate depends on the panel.

**Why AMD does not get a floor:** AMD's public driver interfaces offer FreeSync per display
as on or off (ADLX `IADLXDisplayFreeSync`) and report the display's VRR range, but have no
documented way to change the lower end of that range while the system runs. ADL's
`ADL2_Display_FreeSyncState_Set` takes a refresh rate parameter whose meaning AMD does not
document; if you have AMD hardware and want to find out what it does, that is the place to
start. A manual route some people take is to raise the lower end of the FreeSync range in
the monitor's EDID with a tool such as CRU. That applies to everything, games included.

### Games near 60 fps (NVIDIA, experimental)

A second, separate cause of flicker: below a display's lowest VRR rate the driver shows every
frame two or more times (*frame doubling*, also called LFC). The NVIDIA driver starts doing
that far above the display's real minimum. On a 165 Hz display that goes down to 48 Hz it
starts below 54 fps and stops again above 57 fps, so a game running around there keeps jumping
between about 55 Hz and 110 Hz, and an OLED shows every jump as a change in brightness.

*Reduce flicker in games near 60 fps* changes the hidden driver setting `vrrFrameSplitBehavior`
to `0x80010055`, which makes the driver double frames only when it has to: below the display's
own minimum (48 fps in the example). The control panel works the numbers out for your display.

| | |
| --- | --- |
| **Covers** | Every game and program, also while the app is closed. It is a setting of the graphics adapter, not of a window. |
| **Applying it** | Windows asks for administrator permission, then the graphics driver restarts: all screens go black for a few seconds. Close games and videos first. The app itself keeps running without administrator rights; only this one step asks. |
| **Undo** | Switch it off again in the control panel. The app puts back what was there before: nothing (the driver's own value), or a value you had set yourself. |
| **Driver updates** | A clean driver install can remove the setting. The app checks at start and whenever the display changes, and if it is gone, a notification offers to set it again (once per driver version). |
| **With the refresh floor** | A floor below the full rate makes the driver double frames again below the floor's rate, so for a listed game it brings the switching back at, for example, 82 fps instead of 48. While this setting is on, the hotkey does not add games, and after switching it on the app offers to take listed games with a floor off the list. A game that still flickers, say on loading screens, can be added from the control panel. |
| **Status** | Tested only under Wine against an emulated adapter, not yet on real hardware. The value comes from public reverse-engineering notes on driver 621.12 ([NvidiaGsyncTweaks](https://github.com/Orbmu2k/NvidiaGsyncTweaks), `docs/DRIVER-ANALYSIS.md`); NVIDIA does not document it and may change it in any driver. |

To check that it works: cap a game at 55 fps and watch the monitor's own refresh counter. It
should read about 55 Hz with the setting (about 110 Hz without).

### What was tried and dropped

- **A one-pixel window that redraws at the refresh rate**, to keep the compositor
  presenting. Under NVIDIA's windowed G-SYNC the focused program still drives the panel, so
  the flicker stayed.
- **NVIDIA's per-program *Monitor Technology: Fixed refresh* profile.** It only reaches a
  program the next time that program starts, and the driver can ask for administrator
  rights to change it. The refresh floor does the same job at once.
- **Switching G-SYNC off and on per display.** It works, but the monitor blanks at each
  switch.

## Resource use and overlays

- **While idle** the app sleeps until Windows reports a focus change or an edit to
  `apps.txt`. Besides that it wakes once every five seconds for a moment, in case Windows
  missed announcing something. It holds no graphics device, and no driver library once the
  NVIDIA one has gone unused for a minute.
- **While a fix is held** the driver does the work. The NVIDIA driver library stays loaded
  for that time and a minute after, so switching back and forth between programs does not
  load and start the driver every time. Every five seconds the app asks the driver whether
  the floor is still there and sets it again if not; a display that refuses three times in
  a row is left alone until the focus changes. The AMD driver library is loaded only while
  the AMD fix is switched on.
- **Settings** are written in one piece and only when something in them changed.
- **Overlays:** the app creates no window you can see, no Direct3D, OpenGL or Vulkan surface,
  and loads nothing into other programs. Steam, NVIDIA, Discord, Xbox Game Bar and RivaTuner
  or MSI Afterburner therefore have nothing to hook and do not take it for a game.
- **Hotkey:** the default stays clear of the overlays' own shortcuts (NVIDIA and AMD use Alt
  with a letter or F-key, Steam uses Shift+Tab and F12, Game Bar the Windows key). To change
  it, set for example `hotkey=Ctrl+Alt+F10` in `settings.ini` and restart the app.
  `hotkey=none` switches it off. Keys: A-Z, 0-9, F1-F24, with Ctrl, Alt or Win.
- When the app exits, the log notes how long it ran and how much CPU time it used.

## Control panel

Click the tray icon (left or right) to open it; click elsewhere or press Esc to close it.
It works with the keyboard too: arrow keys or Tab to move, Enter or Space to choose.

| Part | Meaning |
| --- | --- |
| Status line | Whether the fix is on and how many programs it watches, or what is missing. |
| Just used | Shown when the program you were last in is not listed: *Add to list* does the same as the hotkey. A program that ran full screen is added as a game. Right after the app started, before any program took focus, it is the program whose window is on top. |
| Programs on your list | Every listed program with its setting. Click one to see how far the refresh rate may drop while it has focus (steady, or a floor for games), and *Remove from list*. The program you were last in comes first, opened. |
| Reduce flicker for listed programs | The fix itself, on or off. Shown for the graphics driver the app found; with both an NVIDIA and an AMD driver there is one switch for each. |
| Reduce flicker in games near 60 fps | NVIDIA only, opt-in: the driver setting described in [Games near 60 fps](#games-near-60-fps-nvidia-experimental). Says with your display's numbers what it changes and what it costs, and asks before it changes anything. |
| Start with Windows | Starts the app when you sign in. |
| Edit list as text | Opens `apps.txt`. Changes apply as soon as you save. |
| Open log | What the app did and why, useful when something does not work. |
| Quit | Puts the display back and quits. |

Settings, the program list and the log are in `%APPDATA%\VrrDeflicker`.

## Good to know

- **The fix covers the whole display**, not one window. While a listed program has focus,
  a game running beside it on the same display has no VRR either. On NVIDIA, displays the
  listed program is not on are left alone; on AMD every FreeSync display is switched.
- **Store apps and protected games:** a Store app is recognised by its own exe, not by the
  frame Windows draws around it (`ApplicationFrameHost.exe`). A game whose anti-cheat does
  not let other programs look at its process is still recognised by its file name.
- **Driver restarts, updates and sleep:** a driver that does not answer (at sign-in, or
  while it restarts) is asked again after 10 seconds, then less and less often, and at once
  when the displays change or the PC wakes up. A display that could not be given its own
  range back because it was off or not in VRR mode gets it then.
- **Undoing everything:** exit the app. It puts the display back whenever a listed program
  loses focus, when it exits, and when Windows shuts down. It changes nothing else on the
  system besides its own folder, one autostart entry if you tick *Start with Windows*, and the
  driver setting if you choose *Reduce flicker in games near 60 fps*. That one stays until you
  undo it in the control panel, because it is meant to.
- **If the app is killed while a fix is held**, it puts the display back the next time it
  starts.
- **Taking the refresh floor off:** before the floor goes on, the app notes the display's own
  longest time between refreshes (`nvidiaOwnInterval` in `settings.ini`) and writes that
  value back when the floor comes off. Asking the driver for "the default" instead is
  accepted but leaves the floor in place, which would cost games their VRR range. The note
  follows the display: seen without a floor, it takes what the display reports, so a range
  changed with CRU or another monitor on the same output is picked up. If the driver refuses
  the noted value, the app asks it for the longest one it accepts instead.
- **What the app did and when** is in the log: the app's and Windows' version, the graphics
  cards and their driver versions, one line whenever the fix for the focused program
  changes, and what the NVIDIA driver reports about each display's VRR state and maximum
  frame interval.

## Troubleshooting

The status line at the top of the control panel and the yellow notes under it say what is
in the way. The common cases:

| The panel says | What to do |
| --- | --- |
| *Only Intel graphics were found* | Nothing: the app works with NVIDIA and AMD cards only. |
| *The NVIDIA driver is not installed* / *is too old* | Install the current driver from [nvidia.com](https://www.nvidia.com/drivers). The app notices it by itself. |
| *The AMD driver is too old or not installed* | Install the current [AMD Software: Adrenalin Edition](https://www.amd.com/en/support/download/drivers.html), then restart the app. |
| *G-SYNC is off on every display* | NVIDIA Control Panel > Display > *Set up G-SYNC*: tick *Enable G-SYNC, G-SYNC Compatible* and your display. Without it there is no VRR flicker to fix. |
| *No display is on the NVIDIA card* | A laptop whose screen runs through the integrated graphics. Use a monitor on a port wired to the NVIDIA card, or switch the laptop's display mode to the NVIDIA card if it has a MUX switch. |
| *The hotkey ... is taken by another program* | Set another one in `settings.ini`, for example `hotkey=Ctrl+Alt+F10`, and restart the app. |
| *Not fixed: the fix is switched off* | Switch on *Reduce flicker for listed programs* in the panel. |

**It still flickers:** check that the program is on the list (the tray icon's tooltip shows
what is done for the program in front). Games set to *Never below ...* keep some VRR and can
still flicker a little; choose *Steady* for that program to compare. Flicker in games at
50 to 60 fps has another cause: see [Games near 60 fps](#games-near-60-fps-nvidia-experimental).

**Reporting a problem:** please [open an issue](https://github.com/snaketech-tu/vrr-deflicker/issues)
with your GPU, monitor, Windows version and the app's log (control panel, *Open log*). The
log's first lines name the app version, the graphics cards and their driver versions.

## Uninstalling

1. If you switched on *Reduce flicker in games near 60 fps*, switch it off first (it is a
   driver setting and stays otherwise).
2. Untick *Start with Windows*, then *Quit*.
3. Delete `VrrDeflicker.exe` and the folder `%APPDATA%\VrrDeflicker`.

## Building

MinGW-w64, no other dependencies.

```sh
sh build.sh             # Linux, cross-compiles; needs g++-mingw-w64-x86-64
CROSS= sh build.sh      # Windows, in an MSYS2 MINGW64 shell (pacman -S mingw-w64-x86_64-gcc)
```

The exe is linked statically, so it needs no runtime DLLs. The driver libraries
(`nvapi64.dll`, `amdadlx64.dll`) and Direct2D are loaded at run time, only from System32,
and only when needed; a PC without them gets a clear message instead of a startup error.

### Continuous integration and releases

[`ci.yml`](.github/workflows/ci.yml) runs on every push and pull request: the full test
suite below on Linux (cross-build and Wine), and a native build plus the unit tests on
Windows with MSYS2. The built exe is attached to each run as an artifact.

[`release.yml`](.github/workflows/release.yml) runs when a tag `v*` is pushed. It checks that
the tag matches the version in `src/version.h`, runs the tests, builds the exe and attaches
it with its SHA-256 to the GitHub release of that tag, with the notes from
[CHANGELOG.md](CHANGELOG.md). To release: update `src/version.h` and `CHANGELOG.md`, merge,
then create the tag, for example on GitHub under *Releases > Draft a new release > Choose a
tag > v1.1.0 (create on publish)*. If the release already exists, the workflow adds the files
to it.

## Tests

```sh
bash tests/run.sh
```

1. **Unit tests** for the portable logic: list parsing, focus timing, hotkey parsing, the
   floor's arithmetic including the per-program choices, and the bookkeeping of each
   display's own range.
2. **Vendor header check:** the app talks to the drivers through hand-written declarations
   (`src/nvidia_abi.h`, `src/adlx_abi.h`). This step downloads NVIDIA's and AMD's SDK
   headers and verifies struct layouts, function ids, vtable slots and constants against
   them.
3. **End-to-end under Wine:** the real exe runs against mock versions of `nvapi64.dll` and
   `amdadlx64.dll` and the test inspects what it did to them: the refresh floor and the
   FreeSync switch following the focus, the hotkey, older driver versions, a driver that
   drops or turns down the floor, a different floor per program, both drivers at once,
   recovery after being killed, the frame doubling setting (asking first, writing it
   through the elevated helper, undo, noticing that a driver update removed it), and the
   messages for other hardware: Intel only, an NVIDIA or AMD card without a usable driver,
   a laptop whose screen is not on the NVIDIA card, G-SYNC switched off; also the driver
   library's idle time, display changes and waking from sleep, a driver that does not
   answer at first, a display that keeps refusing the floor, and a stale note of a display's
   range. Wine cannot restart a display driver, so there the helper reports that a restart
   of Windows is needed. These run a test build of the exe (`VRRDEFLICKER_TEST`), which adds
   environment switches the release build does not have; `run.sh` checks that.

The mock drivers prove the app's own logic. What a real driver does with the calls is only
known for the hardware named above.

## Source layout

| File | Role |
| --- | --- |
| `src/main.cpp` | The app: tray icon, what the control panel shows, hotkey, following the focus. |
| `src/ui.*` | The control panel and dialogs, drawn with Direct2D and DirectWrite in one dark style. |
| `src/nvidia.*`, `src/nvidia_abi.h` | NVIDIA refresh floor through NVAPI. |
| `src/lfc.*` | NVIDIA frame doubling setting: reading it, the elevated helper that writes it and restarts the driver. |
| `src/amd.*`, `src/adlx_abi.h` | AMD FreeSync switch through ADLX. |
| `src/config.*` | Settings, program list, start with Windows. |
| `src/core.h` | Portable logic shared with the unit tests. |
| `src/gpu.*` | Which graphics cards the PC has, for clear messages and the log. |
| `src/util.*` | Logging, text files, process lookup. |
| `src/version.h` | The version number, used by the exe's resources, the log and the release workflow. |
| `res/` | Icon, manifest, version info. `tools/make_icon.py` draws the icon. |
| `tests/` | The tests above and the mock drivers. |
| `.github/workflows/` | CI and the release build. |

## Disclaimer

This is an independent project, not affiliated with or endorsed by NVIDIA or AMD. It uses
public driver interfaces (NVAPI, ADLX) and one undocumented driver setting, which a driver
update may change. Exiting the app puts the display back; the opt-in driver setting is undone
from the control panel.

## License

Copyright 2026 SnakeTech. Licensed under the [Apache License 2.0](LICENSE): you may use,
change and share the code, also commercially, as long as you keep the license and the
[NOTICE](NOTICE) file with it and mark what you changed.

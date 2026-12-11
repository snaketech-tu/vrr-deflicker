# Changelog

All notable changes to VRR De-Flickerer. Versions follow [semantic versioning](https://semver.org/).

## [1.2.0] - 2026-12-11

Updating from 1.1.0? This release also has the fix of 1.1.1, which was not released on its
own: no AMD warning for the switched-off graphics of a Ryzen CPU.

### Changed
- **Several monitors (NVIDIA):** the refresh floor now goes only on the display the listed
  program is on, and moves with it to another display. The other displays keep VRR. The
  panel's numbers are for the display the program you were just in is on.
- **Floors above half the full rate** (three quarters, or a number set by hand): the panel and
  `apps.txt` now say that a game running between half the full rate and the floor may
  stutter there, because the range no longer spans a factor of two.
- **Less work while idle and on Alt+Tab:** edits to `apps.txt` are announced by Windows
  instead of looked for every two seconds; the safety check runs every five seconds; the
  quick follow-up timer is set once for the moment something is due instead of firing
  every 250 ms; the NVIDIA driver library stays loaded for a minute after its last use
  instead of being loaded and started again on every visit to a listed program; and
  `settings.ini` is written in one piece (temporary file, then replaced) and only when
  something in it changed.
- The log is trimmed while the app runs, not only at start.

### Fixed
- **A driver that stopped answering** (at sign-in, or while it restarts) no longer leaves
  the fix paused until the app is restarted: it is asked again after 10 seconds, then less
  and less often (up to every 5 minutes), and at once when the displays change.
- **Waking from sleep** and display changes now give a display its own range back if it was
  off, disconnected or not in G-SYNC mode when the floor came off.
- **G-SYNC switched on while a listed program has focus** now puts the floor on at once.
- **A display that keeps refusing the floor** is no longer asked again every few seconds:
  after three refusals in a row it is left alone until the focus changes.
- **A display's noted own range that is out of date** (changed with CRU, or another monitor
  on the same output) is replaced with what the display reports when it is seen without a
  floor, and if the driver refuses the noted value, the longest one it accepts is found.
- **Store apps** are recognised by their own exe instead of `ApplicationFrameHost.exe`, and
  a game whose anti-cheat does not let other programs open its process is still recognised
  by its file name. A program that cannot be looked up is no longer looked up again on every
  tick.
- The driver setting's questions can no longer be opened twice, and its helper no longer
  needs a waiting thread (a failed thread start could leave the app "busy" for good).
- A new `apps.txt` written at the first start now names the display's range at its top.
- **The panel's "Just used" card was missing right after the app started** (from Explorer,
  or at sign-in), because no program had taken focus yet. It now offers the program whose
  window is on top, and the panel says how to add a program when there is none.

### Project
- The `VRRDEFLICKER_TEST_*` environment switches exist only in a test build
  (`-DVRRDEFLICKER_TEST`), which `tests/wine_test.sh` builds; `tests/run.sh` checks that the
  release exe has none.
- New end-to-end scenarios: the driver library's idle time, display changes and waking from
  sleep, a driver that does not answer at first, a display that keeps refusing the floor,
  and a stale note of a display's range.

## [1.1.1] - 2026-12-08

### Fixed
- The control panel no longer warns "An AMD graphics card was found, but its driver does not
  offer ... ADLX" on PCs without an AMD graphics card. It came from the graphics built into
  AMD Ryzen CPUs, which many PCs have switched off or unused next to an NVIDIA card. Now only
  graphics that a display is connected to count, switched-off graphics are ignored, and the
  AMD note never shows while the NVIDIA fix works.
- The log says for each graphics card whether it drives a display or is switched off.

## [1.1.0] - 2026-12-08

### New
- **Control panel.** A click on the tray icon (left or right) opens a dark control panel
  instead of the old tray menu, with plain-language explanations, the numbers worked out
  for your display, and keyboard support. Dialogs use the same style.
- **Clear messages for every kind of PC.** The panel, the first-run note and the tray
  tooltip now say precisely what stands in the way, and what to do: Intel graphics only, an
  NVIDIA card without its driver or with one too old, an AMD card whose driver lacks ADLX, a
  laptop whose screen is not on the NVIDIA card, or G-SYNC switched off on every display.
- **Drivers are picked up while the app runs.** Installing, updating or restarting a
  graphics driver no longer needs an app restart, and an NVIDIA driver that stopped
  answering is tried again.
- **Starting the exe again opens the control panel** of the copy that is already running,
  for anyone who cannot find the tray icon.
- **Better bug reports.** The log starts with the app version, the Windows version and every
  graphics card with its driver version.
- **Several monitors:** the panel says that other G-SYNC displays get the same share of their
  own refresh rate.

### Fixed
- The exe no longer fails to start on early Windows 10 releases (before 1607) because of a
  missing `GetDpiForWindow`.
- The tray icon is added reliably when the app starts with Windows before the taskbar is
  ready.
- *Start with Windows* follows the exe when it was moved to another folder.
- Leftover references to the old "tray menu" in messages and in `apps.txt` now point to the
  control panel.

### Project
- GitHub Actions: CI on every push and pull request (Linux cross-build with the full Wine
  end-to-end suite, native Windows build with MSYS2), and a release workflow that builds the
  exe for a `v*` tag and attaches it with its SHA-256.
- The version number lives in `src/version.h` and is used by the exe's resources, the log and
  the release workflow.
- README: hardware support table, troubleshooting, uninstalling, verifying a download.

## [1.0.0] - 2026-11-30

First public release.

- NVIDIA: refresh floor while a listed program has focus (steady for desktop programs, a
  floor that keeps VRR for games), confirmed on an RTX 5070 Ti with a 165 Hz OLED.
- NVIDIA, opt-in: *games near 60 fps* driver setting (`vrrFrameSplitBehavior`).
- AMD, opt-in and experimental: FreeSync switched off while a listed program has focus.
- Hotkey Ctrl+Alt+Shift+V to add or remove the focused program; `apps.txt` program list.

[1.2.0]: https://github.com/snaketech-tu/vrr-deflicker/compare/v1.1.0...v1.2.0
[1.1.1]: https://github.com/snaketech-tu/vrr-deflicker/pull/4
[1.1.0]: https://github.com/snaketech-tu/vrr-deflicker/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/snaketech-tu/vrr-deflicker/releases/tag/v1.0.0

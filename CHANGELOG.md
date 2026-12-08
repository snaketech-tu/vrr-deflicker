# Changelog

All notable changes to VRR De-Flickerer. Versions follow [semantic versioning](https://semver.org/).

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

[1.1.1]: https://github.com/snaketech-tu/vrr-deflicker/compare/v1.1.0...v1.1.1
[1.1.0]: https://github.com/snaketech-tu/vrr-deflicker/compare/v1.0.0...v1.1.0
[1.0.0]: https://github.com/snaketech-tu/vrr-deflicker/releases/tag/v1.0.0

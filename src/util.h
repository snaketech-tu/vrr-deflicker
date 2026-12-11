// Small Windows helpers shared by the modules: text files, the log, process lookup.
#pragma once
#include <windows.h>
#include <string>

std::wstring Lower(std::wstring s);

// UTF-8 text files. ReadTextFile strips a byte-order mark.
bool ReadTextFile(const std::wstring& path, std::wstring& text);
bool WriteTextFile(const std::wstring& path, const std::wstring& text);
// Last-write time as a single number, 0 if the file does not exist.
unsigned long long FileWriteTime(const std::wstring& path);

// Log file: one time-stamped line per call. Does nothing before LogInit. Kept under about
// half a megabyte: past that it is moved to log.txt.old and a new one is started.
void LogInit(const std::wstring& path);
void Log(const wchar_t* format, ...);

// Full path of this exe.
std::wstring ExePath();
// Full path of the exe that owns a window, "" if it cannot be read. For a Store app's
// window, which ApplicationFrameHost.exe owns, the app's own exe. Where Windows will not open
// the process (some anti-cheat protected games), only the file name.
std::wstring WindowExePath(HWND window);
// The device name of the monitor that shows most of the window, e.g. \\.\DISPLAY1; "" for none.
std::wstring MonitorDevice(HWND window);

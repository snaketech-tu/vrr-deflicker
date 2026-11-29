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

// Log file: one time-stamped line per call. Does nothing before LogInit.
void LogInit(const std::wstring& path);
void Log(const wchar_t* format, ...);

// Full path of this exe.
std::wstring ExePath();
// Full path of the exe that owns a window, "" if it cannot be read.
std::wstring WindowExePath(HWND window);

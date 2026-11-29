#include "util.h"
#include <cstdarg>
#include <cstdio>

std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(&s[0], (DWORD)s.size());
    return s;
}

static std::string ToUtf8(const std::wstring& wide) {
    int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(), nullptr, 0, nullptr, nullptr);
    std::string utf8(n, '\0');
    if (n) WideCharToMultiByte(CP_UTF8, 0, wide.data(), (int)wide.size(), &utf8[0], n, nullptr, nullptr);
    return utf8;
}

static std::wstring FromUtf8(const std::string& utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), nullptr, 0);
    std::wstring wide(n, L'\0');
    if (n) MultiByteToWideChar(CP_UTF8, 0, utf8.data(), (int)utf8.size(), &wide[0], n);
    return wide;
}

static const DWORD kShareAll = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;

bool ReadTextFile(const std::wstring& path, std::wstring& text) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, kShareAll, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    std::string bytes;
    char chunk[4096];
    DWORD got = 0;
    while (ReadFile(file, chunk, sizeof(chunk), &got, nullptr) && got) bytes.append(chunk, got);
    CloseHandle(file);
    if (bytes.compare(0, 3, "\xEF\xBB\xBF") == 0) bytes.erase(0, 3);
    text = FromUtf8(bytes);
    return true;
}

static bool WriteBytes(const std::wstring& path, const std::string& bytes, bool append) {
    HANDLE file = CreateFileW(path.c_str(), append ? FILE_APPEND_DATA : GENERIC_WRITE, kShareAll, nullptr,
                              append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(file, bytes.data(), (DWORD)bytes.size(), &written, nullptr);
    CloseHandle(file);
    return ok && written == bytes.size();
}

bool WriteTextFile(const std::wstring& path, const std::wstring& text) {
    return WriteBytes(path, ToUtf8(text), false);
}

static unsigned long long ToNumber(const FILETIME& time) {
    return ((unsigned long long)time.dwHighDateTime << 32) | time.dwLowDateTime;
}

unsigned long long FileWriteTime(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    return ToNumber(data.ftLastWriteTime);
}

static std::wstring g_logPath;

void LogInit(const std::wstring& path) {
    g_logPath = path;
    // keep the log from growing without bound: one previous generation is kept
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) &&
        (data.nFileSizeHigh || data.nFileSizeLow > 512 * 1024))
        MoveFileExW(path.c_str(), (path + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
}

void Log(const wchar_t* format, ...) {
    if (g_logPath.empty()) return;
    wchar_t message[2048];
    va_list args;
    va_start(args, format);
    _vsnwprintf(message, 2047, format, args);
    va_end(args);
    message[2047] = 0;
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t stamp[48];
    _snwprintf(stamp, 47, L"%04d-%02d-%02d %02d:%02d:%02d.%03d  ", now.wYear, now.wMonth, now.wDay, now.wHour,
               now.wMinute, now.wSecond, now.wMilliseconds);
    stamp[47] = 0;
    // one append per line, so a line is never half written when the log is read
    WriteBytes(g_logPath, ToUtf8(std::wstring(stamp) + message + L"\r\n"), true);
}

std::wstring ExePath() {
    wchar_t path[1024];
    DWORD n = GetModuleFileNameW(nullptr, path, 1024);
    return std::wstring(path, n);
}

std::wstring WindowExePath(HWND window) {
    std::wstring path;
    DWORD pid = 0;
    if (!window || !GetWindowThreadProcessId(window, &pid) || !pid) return path;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return path;
    wchar_t buffer[1024];
    DWORD n = 1024;
    if (QueryFullProcessImageNameW(process, 0, buffer, &n)) path.assign(buffer, n);
    CloseHandle(process);
    return path;
}

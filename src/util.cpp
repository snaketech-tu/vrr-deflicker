#include "util.h"
#include <tlhelp32.h>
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

static bool WriteBytes(const std::wstring& path, const std::string& bytes) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, kShareAll, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    BOOL ok = WriteFile(file, bytes.data(), (DWORD)bytes.size(), &written, nullptr);
    CloseHandle(file);
    return ok && written == bytes.size();
}

bool WriteTextFile(const std::wstring& path, const std::wstring& text) {
    return WriteBytes(path, ToUtf8(text));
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
static const LONGLONG kLogLimit = 512 * 1024;

// Keeps the log from growing without bound: one previous generation is kept.
static void RotateLog() {
    MoveFileExW(g_logPath.c_str(), (g_logPath + L".old").c_str(), MOVEFILE_REPLACE_EXISTING);
}

void LogInit(const std::wstring& path) {
    g_logPath = path;
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) && (data.nFileSizeHigh || data.nFileSizeLow > kLogLimit))
        RotateLog();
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
    // One append per line, with the file closed in between, so a line is never half written
    // when the log is read, and Notepad can always open it.
    std::string line = ToUtf8(std::wstring(stamp) + message + L"\r\n");
    HANDLE file = CreateFileW(g_logPath.c_str(), FILE_APPEND_DATA, kShareAll, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(file, line.data(), (DWORD)line.size(), &written, nullptr);
    LARGE_INTEGER size = {};
    bool full = GetFileSizeEx(file, &size) && size.QuadPart > kLogLimit;
    CloseHandle(file);
    if (full) RotateLog();   // a long run keeps to the same limit as the start
}

std::wstring ExePath() {
    wchar_t path[1024];
    DWORD n = GetModuleFileNameW(nullptr, path, 1024);
    return std::wstring(path, n);
}

// Full path of a process's exe, or only its file name where the process cannot be opened.
static std::wstring ProcessPath(DWORD pid) {
    std::wstring path;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process) {
        wchar_t buffer[1024];
        DWORD n = 1024;
        if (QueryFullProcessImageNameW(process, 0, buffer, &n)) path.assign(buffer, n);
        CloseHandle(process);
    }
    if (!path.empty()) return path;
    // A protected process (some games' anti-cheat) can refuse even that. The list of running
    // processes still names it, without opening it.
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return path;
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry))
        if (entry.th32ProcessID == pid) { path = entry.szExeFile; break; }
    CloseHandle(snapshot);
    return path;
}

static bool EndsWith(const std::wstring& text, const wchar_t* tail) {
    std::wstring end = tail;
    return text.size() >= end.size() && Lower(text.substr(text.size() - end.size())) == end;
}

std::wstring WindowExePath(HWND window) {
    DWORD pid = 0;
    if (!window || !GetWindowThreadProcessId(window, &pid) || !pid) return L"";
    std::wstring path = ProcessPath(pid);
    // A Store app's window belongs to ApplicationFrameHost.exe; the app's own process owns a
    // window inside it.
    if (EndsWith(path, L"\\applicationframehost.exe") || Lower(path) == L"applicationframehost.exe") {
        struct Search { DWORD host, app; } search = { pid, 0 };
        EnumChildWindows(window, [](HWND child, LPARAM param) -> BOOL {
            Search* s = (Search*)param;
            DWORD owner = 0;
            GetWindowThreadProcessId(child, &owner);
            if (owner && owner != s->host) { s->app = owner; return FALSE; }
            return TRUE;
        }, (LPARAM)&search);
        if (search.app) {
            std::wstring app = ProcessPath(search.app);
            if (!app.empty()) path = app;
        }
    }
    return path;
}

std::wstring MonitorDevice(HWND window) {
    if (!window) return L"";
    MONITORINFOEXW info = {};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info)) return L"";
    return info.szDevice;
}

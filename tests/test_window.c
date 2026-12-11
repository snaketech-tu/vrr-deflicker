/* Test helper: a plain window that takes the foreground for a number of seconds.
 *   test_window.exe [seconds | Nms] [fullscreen] [once]
 *                                        show a focused window for that long, then exit;
 *                                        "fullscreen" makes it cover the screen as a game does;
 *                                        "once" takes the focus only at the start, without
 *                                        taking it back from a window shown later
 *   test_window.exe hotkey               deliver the app's hotkey message to the tray app
 *   test_window.exe quit                 ask the tray app to exit cleanly
 *   test_window.exe menu                 open the tray app's control panel, as a click on its icon does
 *   test_window.exe key <virtual key>    press a key in the open panel (40 down, 38 up, 13 Enter, 27 Esc)
 *   test_window.exe command <id>         send the tray app a command, as a click in its panel does
 *   test_window.exe displaychange        tell the tray app the displays changed, as Windows does
 *   test_window.exe resume               tell the tray app the PC woke up from sleep, as Windows does
 * Built under several names (flickertest.exe, chrome.exe, ...) so the app sees different programs. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char** argv) {
    static const char* kCommands[] = { "hotkey", "quit", "menu", "key", "command", "displaychange", "resume" };
    for (int i = 0; argc > 1 && i < 7; i++) {
        if (strcmp(argv[1], kCommands[i])) continue;
        HWND tray = FindWindowW(L"VrrDeflickerMain", NULL);
        if (!tray) return 2;
        if (i == 0) PostMessageW(tray, WM_HOTKEY, 1, 0);
        if (i == 1) PostMessageW(tray, WM_CLOSE, 0, 0);
        if (i == 2) PostMessageW(tray, WM_APP + 1, 0, WM_RBUTTONUP);
        if (i == 3 && argc > 2) PostMessageW(tray, WM_KEYDOWN, (WPARAM)atoi(argv[2]), 0);
        if (i == 4 && argc > 2) PostMessageW(tray, WM_COMMAND, (WPARAM)atoi(argv[2]), 0);
        if (i == 5) PostMessageW(tray, WM_DISPLAYCHANGE, 32, MAKELPARAM(1024, 768));
        if (i == 6) PostMessageW(tray, WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC, 0);
        return 0;
    }
    /* "3" = three seconds, "300ms" = 300 milliseconds */
    int duration = argc > 1 ? atoi(argv[1]) : 5;
    if (!(argc > 1 && strstr(argv[1], "ms"))) duration *= 1000;
    int fullscreen = 0, once = 0;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "fullscreen")) fullscreen = 1;
        if (!strcmp(argv[i], "once")) once = 1;
    }
    HWND window = fullscreen
        ? CreateWindowExW(0, L"STATIC", L"test window", WS_POPUP | WS_VISIBLE, 0, 0, GetSystemMetrics(SM_CXSCREEN),
                          GetSystemMetrics(SM_CYSCREEN), NULL, NULL, GetModuleHandleW(NULL), NULL)
        : CreateWindowExW(0, L"STATIC", L"test window", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 400, 300,
                          NULL, NULL, GetModuleHandleW(NULL), NULL);
    SetForegroundWindow(window);
    /* Windows announces every focus change to programs that asked for it, and the tray app
     * relies on that. Wine does not, so the helper announces its own. */
    NotifyWinEvent(EVENT_SYSTEM_FOREGROUND, window, OBJID_WINDOW, CHILDID_SELF);
    DWORD end = GetTickCount() + (DWORD)duration;
    while (GetTickCount() < end) {
        MSG message;
        while (PeekMessageW(&message, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        if (!once && GetForegroundWindow() != window) SetForegroundWindow(window);
        Sleep(50);
    }
    /* Announced while the window still has the focus, as Windows sometimes does: the tray
     * app has to look again a moment later to see that it is gone. */
    NotifyWinEvent(EVENT_SYSTEM_FOREGROUND, GetDesktopWindow(), OBJID_WINDOW, CHILDID_SELF);
    return 0;
}

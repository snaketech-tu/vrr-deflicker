// The app's own windows: the control panel that opens from the tray icon, and dialogs.
// Both are drawn by the app (Direct2D and DirectWrite) in one dark style, so they look the
// same on Windows 10 and 11. The libraries are only loaded when the first window opens, so
// the app sitting in the tray never pays for them.
//
// The panel shows a list of items that main.cpp builds. A click on an item posts
// WM_COMMAND with its id to the owner window, which changes what it must and hands the
// panel a fresh list with ui::RefreshPanel.
#pragma once
#include <windows.h>
#include <string>
#include <vector>

namespace ui {

enum class Tone { Normal, Good, Warn, Muted };

enum class Kind {
    Section,    // small heading above a group of rows
    Note,       // a line of text outside a card; tone Warn draws it as a warning
    Hero,       // a card with a title, text and one button (`action`): the unlisted program
    Toggle,     // a row with a switch: title, text, detail, `on`
    Program,    // a listed program: title, text, `on` = expanded
    Caption,    // a line of small text inside a card, under an expanded program
    Choice,     // a radio choice inside a card: title, text, `on` = chosen
    Action,     // a small button inside a card (`action` is its label); `tone` Warn = destructive
    Link,       // a text button in the panel's footer
};

struct Item {
    Kind kind = Kind::Note;
    UINT id = 0;                // posted as WM_COMMAND on a click; 0: not clickable
    std::wstring title;
    std::wstring text;          // secondary text under the title
    std::wstring detail;        // smaller text under that; lines starting with "\x2022 " are bullets
    std::wstring badge;         // small pill next to the title
    std::wstring action;        // button label (Hero, Action)
    Tone tone = Tone::Normal;   // badge or note colour
    bool on = false;
    bool enabled = true;
    bool sub = false;           // belongs to the expanded program above (indented, no separator)
};

struct Panel {
    std::wstring title;
    std::wstring status;
    Tone statusTone = Tone::Normal;
    std::vector<Item> items;
};

// Opens the panel next to the tray icon (`icon`, or the cursor when the rect is empty).
// False if it cannot be drawn on this PC (no Direct2D).
bool OpenPanel(HWND owner, HINSTANCE instance, const Panel& panel, const RECT& icon);
// Gives an open panel new content, keeping its scroll position. Does nothing when closed.
void RefreshPanel(const Panel& panel);
void ClosePanel();
bool PanelOpen();
// True for a moment after the panel closed because it lost focus: a click on the tray icon
// that took the focus away should close it, not open it again.
bool PanelJustClosed();
// A key for the open panel (arrows, Enter, Space, Esc), as if pressed there.
void PanelKey(UINT key);

// A modal dialog. `body` is paragraphs separated by blank lines; a paragraph starting with
// "## " is a subheading, lines starting with "\x2022 " are bullets. Without `no` it only has
// the `yes` button. Returns true for `yes`.
struct Dialog {
    std::wstring title;
    std::wstring body;
    std::wstring yes = L"OK";
    std::wstring no;
    bool warning = false;
};
bool RunDialog(HINSTANCE instance, const Dialog& dialog);

}  // namespace ui

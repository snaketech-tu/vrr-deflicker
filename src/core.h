// Portable logic with no Windows dependency, so it can be unit-tested anywhere
// (see tests/core_test.cpp).
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace core {

inline std::wstring Trim(const std::wstring& s) {
    static const wchar_t* kSpace = L" \t\r\n\"";
    size_t a = s.find_first_not_of(kSpace);
    if (a == std::wstring::npos) return L"";
    size_t b = s.find_last_not_of(kSpace);
    return s.substr(a, b - a + 1);
}

// "C:\Games\Foo\foo.exe" -> "foo.exe"
inline std::wstring BaseName(const std::wstring& path) {
    size_t p = path.find_last_of(L"\\/");
    return p == std::wstring::npos ? path : path.substr(p + 1);
}

// What a listed program gets while it has focus: how far the display's refresh rate may
// drop. (NVIDIA only; see nvidia.h for how the floor works.)
enum class FloorMode {
    Steady,   // not at all: the display stays at its full refresh rate. No flicker, no VRR.
    Game,     // to half the full rate. Every frame rate still has a multiple inside the remaining
              // range, so VRR keeps working, but the slow rates that flicker most are cut off.
    Strong,   // to three quarters of the full rate. Less flicker still, VRR only above that.
              // The range then spans less than a factor of two, so a frame rate between half
              // the full rate and the floor has no multiple inside it: those frames are paced
              // as on a display without VRR (FloorKeepsVrr).
    Custom,   // to `hz`, written by hand in apps.txt
};

struct Floor {
    FloorMode mode = FloorMode::Steady;
    unsigned hz = 0;   // Custom only
};
inline bool operator==(const Floor& a, const Floor& b) { return a.mode == b.mode && (a.mode != FloorMode::Custom || a.hz == b.hz); }
inline bool operator!=(const Floor& a, const Floor& b) { return !(a == b); }

// The lowest refresh rate in Hz the floor allows on a display whose mode runs at `modeHz`
// and which by itself goes down to `ownMinHz` (0 = not known). Never above the mode's rate,
// and never below what the display does anyway, where a floor would change nothing.
inline unsigned FloorHz(const Floor& floor, unsigned modeHz, unsigned ownMinHz) {
    unsigned hz = modeHz;
    switch (floor.mode) {
    case FloorMode::Steady: break;
    case FloorMode::Game: hz = modeHz / 2; break;
    case FloorMode::Strong: hz = (modeHz * 3 + 2) / 4; break;
    case FloorMode::Custom: hz = floor.hz; break;
    }
    return std::max(std::min(hz, modeHz), std::min(ownMinHz, modeHz));
}

// True if every frame rate below the mode's rate still has a multiple in [floorHz, modeHz],
// so the driver can show it by repeating frames and VRR keeps working all the way down.
// False above half the mode's rate: a frame rate between modeHz / 2 and floorHz then fits
// neither once (below the floor) nor twice (above the mode's rate), and is paced unevenly.
inline bool FloorKeepsVrr(unsigned floorHz, unsigned modeHz) { return modeHz && floorHz * 2 <= modeHz; }

// A program on the user's list.
struct App {
    std::wstring exe;   // file name, lower-case
    Floor floor;
};
inline bool operator==(const App& a, const App& b) { return a.exe == b.exe && a.floor == b.floor; }

inline const App* FindApp(const std::vector<App>& apps, const std::wstring& exe) {
    for (const auto& app : apps)
        if (app.exe == exe) return &app;
    return nullptr;
}

// The word apps.txt uses for a floor: "" (steady), "game", "strong" or the number of Hz.
inline std::wstring FloorWord(const Floor& floor) {
    switch (floor.mode) {
    case FloorMode::Steady: return L"";
    case FloorMode::Game: return L"game";
    case FloorMode::Strong: return L"strong";
    case FloorMode::Custom: return std::to_wstring(floor.hz);
    }
    return L"";
}

// Reads such a word (lower-case). False if it is none: then it is part of the program's name.
inline bool ParseFloorWord(const std::wstring& word, Floor* floor) {
    if (word == L"steady") { *floor = { FloorMode::Steady, 0 }; return true; }
    if (word == L"game") { *floor = { FloorMode::Game, 0 }; return true; }
    if (word == L"strong") { *floor = { FloorMode::Strong, 0 }; return true; }
    if (word.empty() || word.size() > 4) return false;
    unsigned hz = 0;
    for (wchar_t c : word) {
        if (c < L'0' || c > L'9') return false;
        hz = hz * 10 + (unsigned)(c - L'0');
    }
    if (hz == 0) return false;
    *floor = { FloorMode::Custom, hz };
    return true;
}

// Parses apps.txt: one program per line, '#' starts a comment line, paths are reduced to
// the file name, names are lower-cased with `lower`, duplicates are dropped. After a name
// that ends in ".exe" there may be a floor word: "mygame.exe game" or "mygame.exe 100".
template <class LowerFn>
std::vector<App> ParseAppList(const std::wstring& text, LowerFn lower) {
    std::vector<App> apps;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L'\n', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring line = Trim(text.substr(pos, end - pos));
        pos = end + 1;
        if (line.empty() || line[0] == L'#') continue;
        App app;
        size_t gap = line.find_last_of(L" \t");
        if (gap != std::wstring::npos) {
            std::wstring before = lower(Trim(line.substr(0, gap)));
            bool isExe = before.size() > 4 && before.compare(before.size() - 4, 4, L".exe") == 0;
            if (isExe && ParseFloorWord(lower(line.substr(gap + 1)), &app.floor)) line = before;
        }
        app.exe = lower(Trim(BaseName(line)));
        if (!app.exe.empty() && !FindApp(apps, app.exe)) apps.push_back(app);
    }
    return apps;
}

// `minHz` and `maxHz` describe the user's display for the explanation at the top (0 = not
// known, the explanation then stays general).
inline std::wstring FormatAppList(const std::vector<App>& apps, unsigned minHz = 0, unsigned maxHz = 0) {
    std::wstring text =
        L"# Programs VRR De-Flickerer looks after: one per line, file name only\r\n"
        L"# (for example chrome.exe or MyGame.exe). Lines starting with # are ignored.\r\n"
        L"# Changes are picked up automatically when you save this file.\r\n"
        L"#\r\n"
        L"# NVIDIA only: a word after the name says how far the refresh rate may drop while that\r\n"
        L"# program has focus. The control panel (click the tray icon) sets it for you.\r\n"
        L"#   (nothing)  steady: the display stays at its full rate. Best for desktop programs.\r\n"
        L"#   game       never below half the full rate. VRR keeps working. Best for games.\r\n"
        L"#   strong     never below three quarters of the full rate. For games that still flicker.\r\n"
        L"#   a number   never below that many Hz, for example: mygame.exe 100\r\n"
        L"# Above half the full rate (as with strong), a game running from half the full rate up\r\n"
        L"# to the floor is paced as on a display without VRR, so it may stutter there.\r\n";
    if (minHz && maxHz > minHz)
        text += L"# On your display a number makes sense between " + std::to_wstring(minHz + 1) + L" and " + std::to_wstring(maxHz) +
                L": " + std::to_wstring(minHz) + L" Hz is as low as\r\n# the display goes by itself, " + std::to_wstring(maxHz) +
                L" is the same as steady. The higher, the less flicker and the less VRR.\r\n";
    if (minHz && maxHz / 2 > minHz)
        text += L"# Up to " + std::to_wstring(maxHz / 2) + L" VRR keeps working for every frame rate.\r\n";
    for (const auto& app : apps) {
        std::wstring word = FloorWord(app.floor);
        text += app.exe + (word.empty() ? L"" : L" " + word) + L"\r\n";
    }
    return text;
}

// "12,34" <-> {12, 34}
inline std::vector<uint64_t> ParseIds(const std::wstring& text) {
    std::vector<uint64_t> ids;
    uint64_t value = 0;
    bool digits = false;
    for (size_t i = 0; i <= text.size(); i++) {
        wchar_t c = i < text.size() ? text[i] : L',';
        if (c >= L'0' && c <= L'9') {
            value = value * 10 + (uint64_t)(c - L'0');
            digits = true;
        } else {
            if (digits && std::find(ids.begin(), ids.end(), value) == ids.end()) ids.push_back(value);
            value = 0;
            digits = false;
        }
    }
    return ids;
}

// "12:34,56:78" <-> {{12, 34}, {56, 78}}. One entry per key, the first wins; entries that
// are not two numbers are skipped.
typedef std::vector<std::pair<uint64_t, uint64_t>> Pairs;

inline Pairs ParsePairs(const std::wstring& text) {
    Pairs pairs;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L',', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring entry = Trim(text.substr(pos, end - pos));
        pos = end + 1;
        size_t colon = entry.find(L':');
        if (colon == std::wstring::npos || colon == 0 || colon + 1 >= entry.size()) continue;
        uint64_t numbers[2] = { 0, 0 };
        bool valid = true;
        for (size_t i = 0; i < entry.size() && valid; i++) {
            if (i == colon) continue;
            if (entry[i] < L'0' || entry[i] > L'9') valid = false;
            else numbers[i > colon] = numbers[i > colon] * 10 + (uint64_t)(entry[i] - L'0');
        }
        bool known = false;
        for (const auto& pair : pairs) known = known || pair.first == numbers[0];
        if (valid && !known) pairs.emplace_back(numbers[0], numbers[1]);
    }
    return pairs;
}

inline std::wstring FormatPairs(const Pairs& pairs) {
    std::wstring text;
    for (const auto& pair : pairs) {
        if (!text.empty()) text += L",";
        text += std::to_wstring(pair.first) + L":" + std::to_wstring(pair.second);
    }
    return text;
}

inline std::wstring FormatIds(const std::vector<uint64_t>& ids) {
    std::wstring text;
    for (uint64_t id : ids) {
        if (!text.empty()) text += L",";
        text += std::to_wstring(id);
    }
    return text;
}

// An .ini file with one section, as GetPrivateProfileString reads it: "[name]" and a
// "key=value" line per entry.
inline std::wstring FormatIni(const std::wstring& section, const std::vector<std::pair<std::wstring, std::wstring>>& entries) {
    std::wstring text = L"[" + section + L"]\r\n";
    for (const auto& entry : entries) text += entry.first + L"=" + entry.second + L"\r\n";
    return text;
}

// The value noted for `key` in `pairs`, 0 if there is none.
inline uint64_t PairValue(const Pairs& pairs, uint64_t key) {
    for (const auto& pair : pairs)
        if (pair.first == key) return pair.second;
    return 0;
}

inline void ForgetPair(Pairs* pairs, uint64_t key) {
    pairs->erase(std::remove_if(pairs->begin(), pairs->end(), [&](const auto& pair) { return pair.first == key; }), pairs->end());
}

// Notes in `own` what a display reports as the longest time between two refreshes it has by
// itself (microseconds), to put back when a refresh floor comes off. Values up to
// `shortestFloorUs` (plus rounding) could be a floor and are never noted.
// `trusted`: nothing of ours can be on the display (no floor held or owed, and the value is
// none this run has set), so the report replaces what was noted: the display's range, or the
// monitor on that output, may have changed. Otherwise only a longer value is taken, so a
// floor left behind is never mistaken for the display's own.
inline void NoteOwnInterval(Pairs* own, uint64_t id, uint64_t reportedUs, uint64_t shortestFloorUs, bool trusted) {
    if (reportedUs <= shortestFloorUs + 2) return;
    auto known = std::find_if(own->begin(), own->end(), [&](const auto& pair) { return pair.first == id; });
    if (known == own->end()) own->emplace_back(id, reportedUs);
    else if (trusted || known->second < reportedUs) known->second = reportedUs;
}

// Decides when something should be held while a listed program has focus, with a delay
// on both edges so quick Alt+Tab trips do not toggle it back and forth.
class FocusHold {
public:
    enum Action { None, Engage, Release };

    FocusHold(uint64_t engageDelayMs, uint64_t releaseDelayMs)
        : engageDelay_(engageDelayMs), releaseDelay_(releaseDelayMs) {}

    // Call regularly with whether a listed program is focused and a monotonic clock.
    Action Update(bool listedFocused, uint64_t nowMs) {
        if (listedFocused) {
            if (!focused_) { focused_ = true; focusedSince_ = nowMs; }
            lastFocused_ = nowMs;
            if (!engaged_ && nowMs - focusedSince_ >= engageDelay_) {
                engaged_ = true;
                return Engage;
            }
        } else {
            focused_ = false;
            if (engaged_ && nowMs - lastFocused_ >= releaseDelay_) {
                engaged_ = false;
                return Release;
            }
        }
        return None;
    }

    bool Engaged() const { return engaged_; }

    // True while a delay is running, so Update has to be called again soon even if the
    // focus does not change.
    bool Pending() const { return focused_ != engaged_; }

    // While Pending: how long until Update would engage or release, so a single timer can be
    // set for that moment instead of calling Update over and over. 0 otherwise or if overdue.
    uint64_t DueInMs(uint64_t nowMs) const {
        uint64_t since, delay;
        if (focused_ && !engaged_) { since = focusedSince_; delay = engageDelay_; }
        else if (!focused_ && engaged_) { since = lastFocused_; delay = releaseDelay_; }
        else return 0;
        uint64_t passed = nowMs - since;
        return passed >= delay ? 0 : delay - passed;
    }

    // Forget everything, e.g. after the hold was dropped from outside.
    void Reset() { engaged_ = false; focused_ = false; }

private:
    uint64_t engageDelay_, releaseDelay_;
    uint64_t focusedSince_ = 0, lastFocused_ = 0;
    bool focused_ = false, engaged_ = false;
};

// A global keyboard shortcut. The modifier bits and key codes have the values Windows uses
// (MOD_* and virtual-key codes).
struct Hotkey {
    enum : unsigned { Alt = 1, Ctrl = 2, Shift = 4, Win = 8 };
    unsigned modifiers = 0;
    unsigned key = 0;   // 0 = no shortcut
};

inline bool operator==(const Hotkey& a, const Hotkey& b) { return a.modifiers == b.modifiers && a.key == b.key; }

// Parses "Ctrl+Alt+Shift+V" (any case, spaces allowed). Keys: A-Z, 0-9, F1-F24. Ctrl, Alt
// or Win has to be part of it, so the shortcut cannot swallow ordinary typing. "none"
// gives a Hotkey without a key. False if the text is not a usable shortcut.
inline bool ParseHotkey(const std::wstring& text, Hotkey* hotkey) {
    Hotkey parsed;
    bool none = false;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find(L'+', pos);
        if (end == std::wstring::npos) end = text.size();
        std::wstring part = Trim(text.substr(pos, end - pos));
        pos = end + 1;
        for (auto& c : part)
            if (c >= L'a' && c <= L'z') c = (wchar_t)(c - L'a' + L'A');
        unsigned key = 0;
        if (part == L"CTRL" || part == L"CONTROL" || part == L"STRG") parsed.modifiers |= Hotkey::Ctrl;
        else if (part == L"ALT") parsed.modifiers |= Hotkey::Alt;
        else if (part == L"SHIFT") parsed.modifiers |= Hotkey::Shift;
        else if (part == L"WIN") parsed.modifiers |= Hotkey::Win;
        else if (part == L"NONE" || part == L"OFF") none = true;
        else if (part.size() == 1 && ((part[0] >= L'A' && part[0] <= L'Z') || (part[0] >= L'0' && part[0] <= L'9'))) key = part[0];
        else if (part.size() >= 2 && part.size() <= 3 && part[0] == L'F') {
            unsigned n = 0;
            for (size_t i = 1; i < part.size(); i++) {
                if (part[i] < L'0' || part[i] > L'9') return false;
                n = n * 10 + (unsigned)(part[i] - L'0');
            }
            if (n < 1 || n > 24 || part[1] == L'0') return false;
            key = 0x70 + n - 1;   // VK_F1
        } else return false;
        if (key) {
            if (parsed.key) return false;   // two keys
            parsed.key = key;
        }
    }
    if (none) {
        if (parsed.key || parsed.modifiers) return false;
        *hotkey = Hotkey();
        return true;
    }
    if (!parsed.key || !(parsed.modifiers & (Hotkey::Ctrl | Hotkey::Alt | Hotkey::Win))) return false;
    *hotkey = parsed;
    return true;
}

inline std::wstring FormatHotkey(const Hotkey& hotkey) {
    if (!hotkey.key) return L"none";
    std::wstring text;
    if (hotkey.modifiers & Hotkey::Ctrl) text += L"Ctrl+";
    if (hotkey.modifiers & Hotkey::Alt) text += L"Alt+";
    if (hotkey.modifiers & Hotkey::Shift) text += L"Shift+";
    if (hotkey.modifiers & Hotkey::Win) text += L"Win+";
    if (hotkey.key >= 0x70 && hotkey.key <= 0x87) text += L"F" + std::to_wstring(hotkey.key - 0x70 + 1);
    else text += (wchar_t)hotkey.key;
    return text;
}

// The refresh floor (see nvidia.h): the longest time, in nanoseconds, the driver may let pass
// between two refreshes of a display whose mode runs at `modeHz`, so that it never refreshes
// slower than `floorHz` (0 = the mode's own rate, which keeps the refresh rate constant).
// The interval never goes below the mode's frame period times `slack`: Windows reports the
// rate rounded (164.997 Hz reads as 165) and the driver cannot refresh faster than the mode.
// `slack` is one of kFloorSlack, tried in turn if the driver turns a value down. 0 if the
// mode's rate is unknown.
const double kFloorSlack[] = { 1.005, 1.03, 1.10, 1.25 };

inline uint64_t FloorIntervalNs(unsigned modeHz, unsigned floorHz, double slack) {
    if (modeHz == 0) return 0;
    double shortest = 1e9 / modeHz * slack;
    double wanted = floorHz > 0 ? 1e9 / floorHz : 0;
    return (uint64_t)(std::max(shortest, wanted) + 0.5);
}

// The interval as a refresh rate, for messages: 6060606 ns -> 165.0 (Hz).
inline double IntervalHz(uint64_t ns) { return ns ? 1e9 / (double)ns : 0; }

// ---------------------------------------------------------------- frame doubling (lfc.h)
//
// Below a display's lowest VRR rate the NVIDIA driver shows every frame two or more times
// ("frame doubling", LFC). Which multiple it uses is decided by the hidden driver setting
// vrrFrameSplitBehavior. Its meaning comes from public reverse-engineering notes on driver
// 621.12 (github.com/Orbmu2k/NvidiaGsyncTweaks, docs/DRIVER-ANALYSIS.md, section 3):
//   bits 0-7  "stickiness": the multiple in use gets its distance weighted by this / 100
//   bit 16    lowest fit: the lowest multiple whose frame time fits the VRR range wins
//   bit 17    stickiness off
// Without bit 16 the multiple whose frame time is closest to the middle of the VRR range
// wins. On a fast display that middle is high, so doubling starts long before the display's
// lowest rate: on 165 Hz / 48 Hz below about 54 fps, and a game near that keeps jumping
// between the two rates, which an OLED shows as flicker.
const uint32_t kFrameSplitDefault = 0x80000055;   // the driver's own value
const uint32_t kFrameSplitLowestFit = 0x10000;
const uint32_t kFrameSplitNoSticky = 0x20000;
const uint32_t kFrameSplitFix = kFrameSplitDefault | kFrameSplitLowestFit;   // 0x80010055

// The multiple the driver picks for a frame that takes `frameMs`, coming from `current`, on
// a display whose VRR range is [minFrameMs, maxFrameMs] per refresh.
inline int FrameSplit(double frameMs, int current, double minFrameMs, double maxFrameMs, uint32_t value) {
    double mid = (minFrameMs + maxFrameMs) / 2;
    double best = 1e300;
    int chosen = 1;
    for (int n = 1; n < 64; n++) {
        double split = frameMs / n;
        if (split < minFrameMs) break;
        if (split > maxFrameMs) continue;
        if (value & kFrameSplitLowestFit) return n;
        double distance = split > mid ? split - mid : mid - split;
        if (n == current && !(value & kFrameSplitNoSticky)) distance = distance * (value & 0xFF) / 100.0;
        if (distance < best) { best = distance; chosen = n; }
    }
    return chosen;
}

// The frame rates at which doubling starts (coming down from above) and stops again (coming
// back up), on a display that runs at `maxHz` and goes down to `minHz` by itself. To 0.1 fps.
struct DoublingPoint { double starts = 0, stops = 0; };

inline DoublingPoint DoublingFps(unsigned maxHz, unsigned minHz, uint32_t value) {
    DoublingPoint point;
    // Doubling only exists where the range spans at least a factor of two.
    if (!maxHz || !minHz || maxHz < 2 * minHz) return point;
    double minFrame = 1000.0 / maxHz, maxFrame = 1000.0 / minHz;
    for (int tenths = (int)maxHz * 10; tenths >= 10; tenths--)
        if (FrameSplit(10000.0 / tenths, 1, minFrame, maxFrame, value) != 1) { point.starts = (tenths + 1) / 10.0; break; }
    for (int tenths = 10; tenths <= (int)maxHz * 10; tenths++)
        if (FrameSplit(10000.0 / tenths, 2, minFrame, maxFrame, value) == 1) { point.stops = tenths / 10.0; break; }
    return point;
}

// What a driver setting value means for the fix: true if it already doubles as late as it can.
inline bool FrameSplitFixed(bool present, uint32_t value) { return present && (value & kFrameSplitLowestFit); }

// The value to write back when the fix is undone: `before` is what was there before the fix
// ("" = nothing, so the value is deleted again). Returns false for "delete".
inline bool FrameSplitUndo(const std::wstring& before, uint32_t* value) {
    if (before.empty() || before == L"none") return false;
    uint32_t parsed = 0;
    for (wchar_t c : before) {
        unsigned digit;
        if (c >= L'0' && c <= L'9') digit = (unsigned)(c - L'0');
        else if (c >= L'a' && c <= L'f') digit = (unsigned)(c - L'a' + 10);
        else if (c >= L'A' && c <= L'F') digit = (unsigned)(c - L'A' + 10);
        else return false;
        parsed = parsed * 16 + digit;
    }
    if (parsed & kFrameSplitLowestFit) return false;   // was already "fixed" by someone else: back to the driver's own
    *value = parsed;
    return true;
}

}  // namespace core

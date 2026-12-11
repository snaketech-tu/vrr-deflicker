// Unit tests for the portable logic. Build and run natively: sh tests/run.sh
#include "../src/core.h"
#include <cstdio>
#include <cwctype>

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); g_failed++; } } while (0)

static std::wstring Lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

int main() {
    using namespace core;

    CHECK(Trim(L"  \"a b\"\r\n") == L"a b");
    CHECK(Trim(L" \t\r\n").empty());
    CHECK(BaseName(L"C:\\Games\\Foo\\Foo.exe") == L"Foo.exe");
    CHECK(BaseName(L"c:/x/y.exe") == L"y.exe");
    CHECK(BaseName(L"plain.exe") == L"plain.exe");

    // app list: comments, blank lines, BOM-less CRLF, paths, quotes, case, duplicates, no final newline
    auto apps = ParseAppList(L"# comment\r\n\r\nChrome.exe\r\n  \"C:\\Games\\My Game\\Game.EXE\"  \r\nchrome.exe\nlast.exe", Lower);
    CHECK(apps.size() == 3);
    CHECK(apps.size() == 3 && apps[0].exe == L"chrome.exe" && apps[1].exe == L"game.exe" && apps[2].exe == L"last.exe");
    for (const auto& app : apps) CHECK(app.floor == Floor());   // nothing after the name: steady
    CHECK(ParseAppList(L"", Lower).empty());
    CHECK(ParseAppList(L"#only\n#comments\n", Lower).empty());
    CHECK(ParseAppList(FormatAppList(apps), Lower) == apps);       // round trip
    CHECK(ParseAppList(FormatAppList({}), Lower).empty());
    CHECK(ParseAppList(FormatAppList(apps, 48, 165), Lower) == apps);   // the explanation is all comments
    CHECK(FormatAppList(apps, 48, 165).find(L"between 49 and 165") != std::wstring::npos);
    CHECK(FormatAppList(apps, 0, 165).find(L"between") == std::wstring::npos);   // range not known: no numbers

    {   // a floor word after the name
        auto list = ParseAppList(L"a.exe game\nB.EXE  Strong\nc.exe 100\n\"C:\\My Games\\d.exe\" GAME\ne.exe steady\n"
                                 L"my game\nspace game.exe\nf.exe 0\ng.exe 12345\nh.exe fast\na.exe 90\n", Lower);
        CHECK(list.size() == 10);
        auto is = [&](size_t i, const wchar_t* exe, FloorMode mode, unsigned hz = 0) {
            return i < list.size() && list[i].exe == exe && list[i].floor == Floor{ mode, hz };
        };
        CHECK(is(0, L"a.exe", FloorMode::Game));                 // and the later "a.exe 90" is a duplicate
        CHECK(is(1, L"b.exe", FloorMode::Strong));
        CHECK(is(2, L"c.exe", FloorMode::Custom, 100));
        CHECK(is(3, L"d.exe", FloorMode::Game));                 // quoted path with spaces
        CHECK(is(4, L"e.exe", FloorMode::Steady));
        CHECK(is(5, L"my game", FloorMode::Steady));             // no .exe before the word: all of it is the name
        CHECK(is(6, L"space game.exe", FloorMode::Steady));
        CHECK(is(7, L"f.exe 0", FloorMode::Steady));             // not a floor: kept as a name rather than guessed at
        CHECK(is(8, L"g.exe 12345", FloorMode::Steady));
        CHECK(is(9, L"h.exe fast", FloorMode::Steady));
        std::vector<App> mixed = { { L"x.exe", {} }, { L"y.exe", { FloorMode::Game, 0 } }, { L"z z.exe", { FloorMode::Strong, 0 } },
                                   { L"w.exe", { FloorMode::Custom, 75 } } };
        CHECK(ParseAppList(FormatAppList(mixed, 48, 165), Lower) == mixed);   // round trip with floors
        CHECK((Floor{ FloorMode::Custom, 75 } != Floor{ FloorMode::Custom, 80 }));
        CHECK((Floor{ FloorMode::Game, 1 } == Floor{ FloorMode::Game, 2 }));  // hz only counts for Custom
        CHECK(FindApp(mixed, L"y.exe") == &mixed[1] && !FindApp(mixed, L"nope.exe"));
    }
    {   // how far the refresh rate may drop: 165 Hz display that goes down to 48 Hz by itself
        CHECK(FloorHz({ FloorMode::Steady, 0 }, 165, 48) == 165);
        CHECK(FloorHz({ FloorMode::Game, 0 }, 165, 48) == 82);     // at most half, so every frame rate has a multiple in range
        CHECK(FloorHz({ FloorMode::Strong, 0 }, 165, 48) == 124);
        CHECK(FloorHz({ FloorMode::Custom, 100 }, 165, 48) == 100);
        CHECK(FloorHz({ FloorMode::Custom, 500 }, 165, 48) == 165); // never above the mode's rate
        CHECK(FloorHz({ FloorMode::Custom, 30 }, 165, 48) == 48);   // never below what the display does anyway
        CHECK(FloorHz({ FloorMode::Game, 0 }, 60, 48) == 48);       // narrow range: a game floor changes nothing
        CHECK(FloorHz({ FloorMode::Game, 0 }, 144, 0) == 72);       // the display's own minimum is not known
        CHECK(FloorHz({ FloorMode::Game, 0 }, 240, 48) == 120);
        CHECK(FloorHz({ FloorMode::Strong, 0 }, 240, 48) == 180);
        CHECK(FloorHz({ FloorMode::Game, 0 }, 60, 100) == 60);      // nonsense minimum: still never above the mode's rate
        for (unsigned hz : { 60u, 75u, 120u, 144u, 165u, 240u, 360u })
            CHECK(FloorHz({ FloorMode::Game, 0 }, hz, 0) * 2 <= hz);
        // above half the full rate some frame rates have no multiple left in the range
        CHECK(FloorKeepsVrr(82, 165) && FloorKeepsVrr(48, 165));
        CHECK(!FloorKeepsVrr(124, 165) && !FloorKeepsVrr(83, 165) && !FloorKeepsVrr(165, 165));
        CHECK(!FloorKeepsVrr(0, 0));
        for (unsigned hz : { 60u, 75u, 120u, 144u, 165u, 240u, 360u })
            CHECK(FloorKeepsVrr(FloorHz({ FloorMode::Game, 0 }, hz, 0), hz) && !FloorKeepsVrr(FloorHz({ FloorMode::Strong, 0 }, hz, 0), hz));
        CHECK(FormatAppList({}, 48, 165).find(L"Up to 82 VRR keeps working") != std::wstring::npos);
        CHECK(FormatAppList({}, 48, 60).find(L"Up to") == std::wstring::npos);   // no room for a floor that keeps VRR
        CHECK(FormatAppList({}).find(L"may stutter") != std::wstring::npos);      // the warning is there in general
    }
    {   // a display's own interval, noted to put it back when a floor comes off (60 Hz mode: steady floor 16750 us)
        Pairs own;
        NoteOwnInterval(&own, 1, 16752, 16750, true);
        CHECK(own.empty());                                         // could be a floor: never noted
        NoteOwnInterval(&own, 1, 20833, 16750, false);
        CHECK(PairValue(own, 1) == 20833);
        NoteOwnInterval(&own, 1, 33334, 16750, false);
        CHECK(PairValue(own, 1) == 33334);                          // a longer one is always taken
        NoteOwnInterval(&own, 1, 20833, 16750, false);
        CHECK(PairValue(own, 1) == 33334);                          // a shorter one could be a floor left behind
        NoteOwnInterval(&own, 1, 20833, 16750, true);
        CHECK(PairValue(own, 1) == 20833);                          // unless nothing of ours can be on the display
        NoteOwnInterval(&own, 2, 41667, 16750, true);
        CHECK(own.size() == 2 && PairValue(own, 2) == 41667 && PairValue(own, 3) == 0);
        ForgetPair(&own, 1);
        CHECK(own.size() == 1 && PairValue(own, 1) == 0);
        ForgetPair(&own, 9);
        CHECK(own.size() == 1);
    }
    CHECK(FormatIni(L"settings", { { L"a", L"1" }, { L"b", L"" } }) == L"[settings]\r\na=1\r\nb=\r\n");
    CHECK(FormatIni(L"s", {}) == L"[s]\r\n");

    CHECK(ParseIds(L"").empty());
    CHECK((ParseIds(L"12,34") == std::vector<uint64_t>{12, 34}));
    CHECK((ParseIds(L" 7 , 7,x,18446744073709551615") == std::vector<uint64_t>{7, 18446744073709551615ull}));
    CHECK(FormatIds({}) == L"");
    CHECK(FormatIds({1, 22}) == L"1,22");
    CHECK(ParseIds(FormatIds({5, 6, 7})) == (std::vector<uint64_t>{5, 6, 7}));

    CHECK(ParsePairs(L"").empty());
    CHECK((ParsePairs(L"2147881088:20833") == Pairs{{2147881088ull, 20833}}));
    CHECK((ParsePairs(L" 1:20833 , 2:20833,1:5") == Pairs{{1, 20833}, {2, 20833}}));   // equal values kept, first key wins
    CHECK(ParsePairs(L"1,:2,3:,x:4,5:y,6:7:8,-1:2").empty());                          // not two numbers
    CHECK((ParsePairs(L"junk,9:10") == Pairs{{9, 10}}));
    CHECK(FormatPairs({}) == L"");
    CHECK(FormatPairs({{1, 2}, {30, 40}}) == L"1:2,30:40");
    CHECK(ParsePairs(FormatPairs({{7, 8}, {9, 8}})) == (Pairs{{7, 8}, {9, 8}}));

    {   // engages only after the delay, releases only after the delay
        FocusHold h(700, 3000);
        CHECK(h.Update(false, 0) == FocusHold::None);
        CHECK(h.Update(true, 1000) == FocusHold::None);
        CHECK(h.Update(true, 1500) == FocusHold::None);
        CHECK(h.Update(true, 1700) == FocusHold::Engage);
        CHECK(h.Engaged());
        CHECK(h.Update(true, 2200) == FocusHold::None);
        CHECK(h.Update(false, 2700) == FocusHold::None);
        CHECK(h.Update(false, 5100) == FocusHold::None);      // 2900 ms after last focus
        CHECK(h.Update(false, 5200) == FocusHold::Release);
        CHECK(!h.Engaged());
        CHECK(h.Update(false, 9000) == FocusHold::None);
    }
    {   // a short visit never engages
        FocusHold h(700, 3000);
        CHECK(h.Update(true, 0) == FocusHold::None);
        CHECK(h.Update(false, 500) == FocusHold::None);
        CHECK(h.Update(true, 600) == FocusHold::None);        // delay starts again
        CHECK(h.Update(true, 1200) == FocusHold::None);
        CHECK(h.Update(true, 1300) == FocusHold::Engage);
    }
    {   // a quick Alt+Tab away and back keeps the hold
        FocusHold h(700, 3000);
        h.Update(true, 0);
        CHECK(h.Update(true, 700) == FocusHold::Engage);
        CHECK(h.Update(false, 1000) == FocusHold::None);
        CHECK(h.Update(true, 2500) == FocusHold::None);
        CHECK(h.Engaged());
        CHECK(h.Update(false, 5400) == FocusHold::None);      // 2900 ms after last focus at 2500
        CHECK(h.Update(false, 5500) == FocusHold::Release);
    }
    {   // Reset drops the hold and restarts the delay
        FocusHold h(700, 3000);
        h.Update(true, 0);
        h.Update(true, 700);
        h.Reset();
        CHECK(!h.Engaged());
        CHECK(h.Update(true, 800) == FocusHold::None);
        CHECK(h.Update(true, 1500) == FocusHold::Engage);
    }
    {   // Pending says when Update needs calling again without a focus change
        FocusHold h(700, 3000);
        CHECK(!h.Pending());
        h.Update(true, 0);
        CHECK(h.Pending());                                    // waiting to engage
        h.Update(true, 700);
        CHECK(!h.Pending());                                   // engaged and focused: nothing to wait for
        h.Update(false, 800);
        CHECK(h.Pending());                                    // waiting to release
        h.Update(false, 3800);
        CHECK(!h.Pending());
        h.Update(true, 4000);
        h.Update(false, 4100);
        CHECK(!h.Pending());                                   // short visit ended: idle again
        h.Update(true, 5000);
        h.Reset();
        CHECK(!h.Pending());
    }
    {   // works from time zero and with zero delays
        FocusHold h(0, 0);
        CHECK(h.Update(true, 0) == FocusHold::Engage);
        CHECK(h.Update(false, 0) == FocusHold::Release);
    }
    {   // DueInMs says when to call Update again, so one timer can be set for that moment
        FocusHold h(700, 3000);
        CHECK(h.DueInMs(0) == 0);                              // nothing pending
        h.Update(true, 1000);
        CHECK(h.DueInMs(1000) == 700);
        CHECK(h.DueInMs(1500) == 200);
        CHECK(h.DueInMs(1700) == 0 && h.DueInMs(9999) == 0);   // due or overdue
        CHECK(h.Update(true, 1000 + h.DueInMs(1000)) == FocusHold::Engage);   // exactly then
        CHECK(h.DueInMs(1700) == 0);                           // engaged and focused: nothing pending
        h.Update(false, 2000);
        CHECK(h.DueInMs(2000) == 2700);                        // counted from the last time it was focused (1700)
        CHECK(h.DueInMs(4500) == 200);
        CHECK(h.Update(false, 4699) == FocusHold::None);
        CHECK(h.Update(false, 2000 + h.DueInMs(2000)) == FocusHold::Release);
        CHECK(h.DueInMs(5000) == 0);
    }

    {   // hotkeys
        Hotkey k;
        CHECK(ParseHotkey(L"Ctrl+Alt+Shift+V", &k) && k.modifiers == (Hotkey::Ctrl | Hotkey::Alt | Hotkey::Shift) && k.key == 'V');
        CHECK(ParseHotkey(L" ctrl + alt + f10 ", &k) && k.modifiers == (Hotkey::Ctrl | Hotkey::Alt) && k.key == 0x79);
        CHECK(ParseHotkey(L"Strg+Shift+7", &k) && k.modifiers == (Hotkey::Ctrl | Hotkey::Shift) && k.key == '7');
        CHECK(ParseHotkey(L"Win+F24", &k) && k.modifiers == Hotkey::Win && k.key == 0x87);
        CHECK(ParseHotkey(L"V+Alt", &k) && k.modifiers == Hotkey::Alt && k.key == 'V');
        CHECK(ParseHotkey(L"none", &k) && k.key == 0 && k.modifiers == 0);
        CHECK(ParseHotkey(L"Off", &k) && k.key == 0);
        Hotkey untouched;
        untouched.key = 'Q';
        untouched.modifiers = Hotkey::Ctrl;
        const wchar_t* bad[] = { L"", L"V", L"Shift+V", L"Ctrl", L"Ctrl+Alt", L"Ctrl+A+B", L"Ctrl+F25", L"Ctrl+F0", L"Ctrl+F01",
                                 L"Ctrl+F1F", L"Ctrl++V", L"Ctrl+Space", L"Ctrl+none", L"Ctrl+F1x", L"Ctrl+\u00e4" };
        for (const wchar_t* text : bad) {
            Hotkey copy = untouched;
            CHECK(!ParseHotkey(text, &copy));
            CHECK(copy == untouched);                          // left alone on failure
        }
        CHECK(ParseHotkey(L"Ctrl+F", &k) && k.key == 'F');      // the letter, not a function key
        CHECK(FormatHotkey(Hotkey()) == L"none");
        const wchar_t* canonical[] = { L"Ctrl+Alt+Shift+V", L"Ctrl+Alt+F10", L"Alt+Win+F1", L"Ctrl+0", L"Ctrl+Alt+Shift+Win+Z" };
        for (const wchar_t* text : canonical) {
            CHECK(ParseHotkey(text, &k));
            CHECK(FormatHotkey(k) == text);                    // round trip
        }
    }
    {   // refresh floor
        CHECK(FloorIntervalNs(0, 0, kFloorSlack[0]) == 0);                 // mode unknown: nothing to set
        uint64_t at165 = FloorIntervalNs(165, 0, kFloorSlack[0]);
        CHECK(at165 == 6090909);                                         // 165 Hz mode, held at about 164.2 Hz
        CHECK(IntervalHz(at165) > 164 && IntervalHz(at165) < 165);
        // never shorter than the true frame period of a rate Windows rounded up (164.997 Hz reads 165)
        CHECK(at165 > (uint64_t)(1e9 / 164.997));
        CHECK(FloorIntervalNs(60, 0, kFloorSlack[0]) == 16750000);
        // each step of the ladder is longer than the one before
        for (size_t i = 1; i < sizeof(kFloorSlack) / sizeof(kFloorSlack[0]); i++)
            CHECK(FloorIntervalNs(165, 0, kFloorSlack[i]) > FloorIntervalNs(165, 0, kFloorSlack[i - 1]));
        CHECK(FloorIntervalNs(165, 120, kFloorSlack[0]) == 8333333);       // a chosen floor below the mode's rate
        CHECK(FloorIntervalNs(165, 120, kFloorSlack[3]) == 8333333);       // the ladder does not move a chosen floor
        CHECK(FloorIntervalNs(60, 165, kFloorSlack[0]) == 16750000);       // a floor above the mode's rate is the mode's rate
        CHECK(IntervalHz(0) == 0);
    }
    {   // frame doubling: the numbers of the published analysis of the driver (DRIVER-ANALYSIS.md, section 3)
        auto near = [](double a, double b) { return a > b - 0.15 && a < b + 0.15; };
        const unsigned rates[] = { 120, 144, 240, 360 };   // all with VRR down to 48 Hz
        const double expect[][2] = { { 50.0, 52.8 }, { 52.5, 55.5 }, { 58.4, 61.6 }, { 61.8, 65.2 } };
        for (int i = 0; i < 4; i++) {
            DoublingPoint p = DoublingFps(rates[i], 48, kFrameSplitDefault);
            CHECK(near(p.starts, expect[i][0]));
            CHECK(near(p.stops, expect[i][1]));
        }
        DoublingPoint here = DoublingFps(165, 48, kFrameSplitDefault);   // the user's display
        CHECK(here.starts > 54 && here.starts < 55 && here.stops > 57 && here.stops < 58);
        DoublingPoint fixed = DoublingFps(165, 48, kFrameSplitFix);
        CHECK(near(fixed.starts, 48) && near(fixed.stops, 48));         // lowest fit: only below the display's own minimum
        CHECK(DoublingFps(165, 0, kFrameSplitDefault).starts == 0);     // range not known
        CHECK(DoublingFps(60, 48, kFrameSplitDefault).starts == 0);     // range too narrow to double frames at all
        CHECK(FrameSplit(1000.0 / 30, 1, 1000.0 / 360, 1000.0 / 48, kFrameSplitDefault) == 3);   // 30 fps at 360 Hz
        CHECK(FrameSplit(1000.0 / 30, 1, 1000.0 / 360, 1000.0 / 48, kFrameSplitFix) == 2);
        CHECK(kFrameSplitFix == 0x80010055u);
        CHECK(FrameSplitFixed(true, kFrameSplitFix) && !FrameSplitFixed(true, kFrameSplitDefault) && !FrameSplitFixed(false, kFrameSplitFix));
        uint32_t v = 0;
        CHECK(!FrameSplitUndo(L"", &v) && !FrameSplitUndo(L"none", &v));   // was not there: delete it again
        CHECK(FrameSplitUndo(L"80000032", &v) && v == 0x80000032u);      // someone's own value: put it back
        CHECK(!FrameSplitUndo(L"80010055", &v));                         // was already the fix: back to the driver's own
        CHECK(!FrameSplitUndo(L"zz", &v));
    }

    printf(g_failed ? "%d check(s) FAILED\n" : "core tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}

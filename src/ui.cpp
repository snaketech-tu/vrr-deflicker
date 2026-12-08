// The control panel and dialogs (ui.h), drawn with Direct2D and DirectWrite.
#include "ui.h"

#include <d2d1.h>
#include <dwrite.h>
#include <algorithm>
#include <cstdint>
#include <memory>

#include "util.h"

namespace ui {
namespace {

// ---------------------------------------------------------------- style

// A dark palette that matches the icon: spot-black surfaces, the icon's mint green as accent.
const UINT32 kBackground = 0x1A1A1E;
const UINT32 kCard = 0x242429;
const UINT32 kCardBorder = 0x2E2E35;
const UINT32 kHover = 0x2E2E35;
const UINT32 kPressed = 0x35353D;
const UINT32 kSeparator = 0x2E2E35;
const UINT32 kWindowBorder = 0x3A3A42;
const UINT32 kText = 0xF4F4F5;
const UINT32 kText2 = 0xA8A8B3;
const UINT32 kText3 = 0x7A7A86;
const UINT32 kBodyText = 0xCFCFD6;
const UINT32 kAccent = 0x34D399;
const UINT32 kOnAccent = 0x06281A;
const UINT32 kWarn = 0xFBBF24;
const UINT32 kDanger = 0xF87171;
const UINT32 kFooter = 0x151518;

D2D1_COLOR_F Color(UINT32 rgb, float alpha = 1) { return D2D1::ColorF(rgb, alpha); }

UINT32 ToneColor(Tone tone) {
    switch (tone) {
    case Tone::Good: return kAccent;
    case Tone::Warn: return kWarn;
    case Tone::Muted: return kText3;
    case Tone::Normal: break;
    }
    return kText2;
}

enum Font { FHeader, FRow, FChoice, FBody, FSmall, FSection, FBadge, FButton, FDialogTitle, FDialogBody, FDialogHeading, FCount };
struct FontSpec { float size; DWRITE_FONT_WEIGHT weight; };
const FontSpec kFonts[FCount] = {
    { 15.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD },   // FHeader
    { 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD },   // FRow
    { 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD },   // FChoice
    { 12.5f, DWRITE_FONT_WEIGHT_NORMAL },      // FBody
    { 11.5f, DWRITE_FONT_WEIGHT_NORMAL },      // FSmall
    { 11.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD },   // FSection
    { 10.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD },   // FBadge
    { 13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD },   // FButton
    { 19.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD },   // FDialogTitle
    { 13.5f, DWRITE_FONT_WEIGHT_NORMAL },      // FDialogBody
    { 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD },   // FDialogHeading
};

template <class T> void Release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

// ---------------------------------------------------------------- shared graphics objects

// Loaded while at least one window is open.
struct Graphics {
    bool ok = false;
    HMODULE d2dLibrary = nullptr, dwriteLibrary = nullptr, dwmLibrary = nullptr;
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* dwrite = nullptr;
    ID2D1StrokeStyle* round = nullptr;
    IDWriteTextFormat* fonts[FCount] = {};
    HRESULT(WINAPI* setWindowAttribute)(HWND, DWORD, LPCVOID, DWORD) = nullptr;
};
Graphics gfx;

// The DPI of the screen a window is on. GetDpiForWindow is looked up at run time, so the exe
// also starts on Windows 10 releases before 1607, which do not have it.
UINT WindowDpi(HWND window) {
    typedef UINT(WINAPI * GetDpiForWindowFn)(HWND);
    static GetDpiForWindowFn getDpi = (GetDpiForWindowFn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow");
    UINT dpi = getDpi ? getDpi(window) : 0;
    if (!dpi) {
        HDC screen = GetDC(nullptr);
        dpi = screen ? (UINT)GetDeviceCaps(screen, LOGPIXELSY) : 96;
        if (screen) ReleaseDC(nullptr, screen);
    }
    return dpi ? dpi : 96;
}

// The best font Windows has: Segoe UI Variable on Windows 11, Segoe UI before.
std::wstring PickFamily() {
    IDWriteFontCollection* fonts = nullptr;
    std::wstring chosen = L"Segoe UI";
    if (FAILED(gfx.dwrite->GetSystemFontCollection(&fonts, FALSE))) return chosen;
    bool found = false;
    for (const wchar_t* name : { L"Segoe UI Variable Text", L"Segoe UI", L"Tahoma", L"Arial" }) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(fonts->FindFamilyName(name, &index, &exists)) && exists) { chosen = name; found = true; break; }
    }
    // none of them (a stripped-down system): the first family there is
    IDWriteFontFamily* family = nullptr;
    IDWriteLocalizedStrings* names = nullptr;
    wchar_t name[100] = L"";
    if (!found && fonts->GetFontFamilyCount() && SUCCEEDED(fonts->GetFontFamily(0, &family)) &&
        SUCCEEDED(family->GetFamilyNames(&names)) && SUCCEEDED(names->GetString(0, name, 100)))
        chosen = name;
    if (names) names->Release();
    if (family) family->Release();
    fonts->Release();
    Log(L"ui: font %ls", chosen.c_str());
    return chosen;
}

// Set up the first time a window opens, then kept: unloading DirectWrite while its font
// cache may still be busy is not worth the few megabytes.
bool GraphicsAcquire() {
    static bool tried = false;
    if (tried) return gfx.ok;
    tried = true;
    gfx.d2dLibrary = LoadLibraryW(L"d2d1.dll");
    gfx.dwriteLibrary = LoadLibraryW(L"dwrite.dll");
    gfx.dwmLibrary = LoadLibraryW(L"dwmapi.dll");
    if (gfx.dwmLibrary)
        gfx.setWindowAttribute = (decltype(gfx.setWindowAttribute))(void*)GetProcAddress(gfx.dwmLibrary, "DwmSetWindowAttribute");
    typedef HRESULT(WINAPI * CreateD2d)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS*, void**);
    typedef HRESULT(WINAPI * CreateDwrite)(DWRITE_FACTORY_TYPE, REFIID, IUnknown**);
    CreateD2d createD2d = gfx.d2dLibrary ? (CreateD2d)(void*)GetProcAddress(gfx.d2dLibrary, "D2D1CreateFactory") : nullptr;
    CreateDwrite createDwrite = gfx.dwriteLibrary ? (CreateDwrite)(void*)GetProcAddress(gfx.dwriteLibrary, "DWriteCreateFactory") : nullptr;
    if (!createD2d || !createDwrite ||
        FAILED(createD2d(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory), nullptr, (void**)&gfx.d2d)) ||
        FAILED(createDwrite(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)&gfx.dwrite))) {
        Log(L"ui: Direct2D or DirectWrite is not available, falling back to plain Windows menus and message boxes");
        return false;
    }
    gfx.d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                           D2D1_LINE_JOIN_ROUND),
                               nullptr, 0, &gfx.round);
    std::wstring family = PickFamily();
    for (int i = 0; i < FCount; i++) {
        if (FAILED(gfx.dwrite->CreateTextFormat(family.c_str(), nullptr, kFonts[i].weight, DWRITE_FONT_STYLE_NORMAL,
                                                DWRITE_FONT_STRETCH_NORMAL, kFonts[i].size, L"en-us", &gfx.fonts[i]))) {
            Log(L"ui: font %ls could not be set up", family.c_str());
            return false;
        }
    }
    gfx.ok = true;
    return true;
}

// Dark title bar, rounded corners and a matching border on Windows 11. Older Windows
// ignores what it does not know.
void StyleWindow(HWND window) {
    if (!gfx.setWindowAttribute) return;
    const DWORD kDarkMode = 20, kCorners = 33, kBorderColor = 34;
    BOOL dark = TRUE;
    int round = 2;   // DWMWCP_ROUND
    COLORREF border = RGB((kWindowBorder >> 16) & 0xFF, (kWindowBorder >> 8) & 0xFF, kWindowBorder & 0xFF);
    gfx.setWindowAttribute(window, kDarkMode, &dark, sizeof dark);
    gfx.setWindowAttribute(window, kCorners, &round, sizeof round);
    gfx.setWindowAttribute(window, kBorderColor, &border, sizeof border);
}

// ---------------------------------------------------------------- text

struct ComRelease {
    void operator()(IUnknown* p) const { if (p) p->Release(); }
};

// A laid out piece of text and its size.
struct Text {
    std::unique_ptr<IDWriteTextLayout, ComRelease> layout;
    float width = 0, height = 0;
    explicit operator bool() const { return (bool)layout; }
};

Text MakeText(const std::wstring& text, Font font, float maxWidth, bool wrap = true) {
    Text result;
    if (text.empty() || !gfx.ok) return result;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(gfx.dwrite->CreateTextLayout(text.c_str(), (UINT32)text.size(), gfx.fonts[font], std::max(maxWidth, 1.0f), 10000.0f, &layout)))
        return result;
    layout->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!wrap) {   // one line: cut with an ellipsis if it does not fit
        DWRITE_TRIMMING trimming = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        IDWriteInlineObject* ellipsis = nullptr;
        if (SUCCEEDED(gfx.dwrite->CreateEllipsisTrimmingSign(gfx.fonts[font], &ellipsis))) {
            layout->SetTrimming(&trimming, ellipsis);
            ellipsis->Release();
        }
    }
    DWRITE_TEXT_METRICS metrics = {};
    layout->GetMetrics(&metrics);
    result.layout.reset(layout);
    result.width = std::min(metrics.widthIncludingTrailingWhitespace, maxWidth);
    result.height = metrics.height;
    return result;
}

// Splits at "\n\n" (paragraphs) or "\n" (lines).
std::vector<std::wstring> Split(const std::wstring& text, const std::wstring& separator) {
    std::vector<std::wstring> parts;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(separator, start);
        if (end == std::wstring::npos) end = text.size();
        parts.push_back(text.substr(start, end - start));
        start = end + separator.size();
    }
    return parts;
}

bool IsBullet(const std::wstring& line) { return line.size() > 2 && line[0] == L'\x2022' && line[1] == L' '; }

// A block of text in which lines starting with "\x2022 " are bullets.
struct Lines {
    struct Line { Text text; bool bullet = false; float y = 0; };
    std::vector<Line> lines;
    float height = 0;
};
const float kBulletIndent = 14;

Lines MakeLines(const std::wstring& text, Font font, float width, float bulletGap) {
    Lines block;
    if (text.empty()) return block;
    for (const std::wstring& raw : Split(text, L"\n")) {
        Lines::Line line;
        line.bullet = IsBullet(raw);
        line.text = MakeText(line.bullet ? raw.substr(2) : raw, font, line.bullet ? width - kBulletIndent : width);
        if (!line.text) continue;
        if (!block.lines.empty()) block.height += line.bullet ? bulletGap : bulletGap + 2;
        line.y = block.height;
        block.height += line.text.height;
        block.lines.push_back(std::move(line));
    }
    return block;
}

// ---------------------------------------------------------------- a window drawn by the app

struct Target {
    D2D1_RECT_F rect;   // in content coordinates when `scrolls`, else window coordinates
    bool scrolls;
    int ref;            // what it stands for, up to the window
    UINT id;            // for keeping the keyboard focus across a refresh
};

bool Inside(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x < r.right && y >= r.top && y < r.bottom; }
D2D1_RECT_F Rect(float x, float y, float w, float h) { return D2D1::RectF(x, y, x + w, y + h); }

class Surface {
public:
    virtual ~Surface() = default;

    HWND window = nullptr;
    HINSTANCE instance = nullptr;
    float dpi = 96;
    float width = 0, height = 0;           // window size in DIPs
    float viewTop = 0, viewBottom = 0;     // the scrolling part of the window
    float contentHeight = 0;               // height of the scrolling content
    float scroll = 0;
    std::vector<Target> targets;
    int hover = -1, pressed = -1, focus = -1;
    bool focusVisible = false;

    ID2D1HwndRenderTarget* target = nullptr;
    ID2D1SolidColorBrush* brush = nullptr;

    // Works out sizes and fills `targets`. `maxHeight` is how tall the window may get.
    virtual void Layout(float maxHeight) = 0;
    virtual void Draw() = 0;
    virtual void Activate(int targetIndex) = 0;
    virtual void Escape() = 0;
    virtual void OnDeactivate() {}
    virtual void OnTargetCreated() {}
    virtual void OnTargetLost() {}
    virtual LRESULT HitTestNonClient(float, float) { return HTCLIENT; }

    float Px(float dip) const { return dip * dpi / 96.0f; }
    float MaxScroll() const { return std::max(0.0f, contentHeight - (viewBottom - viewTop)); }

    void Fill(const D2D1_RECT_F& r, UINT32 rgb, float radius = 0, float alpha = 1) {
        brush->SetColor(Color(rgb, alpha));
        if (radius > 0) target->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush);
        else target->FillRectangle(r, brush);
    }
    void Stroke(const D2D1_RECT_F& r, UINT32 rgb, float radius, float width = 1, float alpha = 1) {
        brush->SetColor(Color(rgb, alpha));
        target->DrawRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush, width);
    }
    void Circle(float x, float y, float r, UINT32 rgb, float alpha = 1) {
        brush->SetColor(Color(rgb, alpha));
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), brush);
    }
    void Ring(float x, float y, float r, UINT32 rgb, float width, float alpha = 1) {
        brush->SetColor(Color(rgb, alpha));
        target->DrawEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), r, r), brush, width);
    }
    void Line(float x0, float y0, float x1, float y1, UINT32 rgb, float width = 1, float alpha = 1) {
        brush->SetColor(Color(rgb, alpha));
        target->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1), brush, width, gfx.round);
    }
    void Write(const Text& text, float x, float y, UINT32 rgb, float alpha = 1) {
        if (!text) return;
        brush->SetColor(Color(rgb, alpha));
        target->DrawTextLayout(D2D1::Point2F(x, y), text.layout.get(), brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
    void WriteLines(const Lines& block, float x, float y, UINT32 rgb, UINT32 bulletRgb, float alpha = 1) {
        for (const Lines::Line& line : block.lines) {
            if (line.bullet) {
                UINT32 count = 0;
                line.text.layout->GetLineMetrics(nullptr, 0, &count);
                std::vector<DWRITE_LINE_METRICS> metrics(std::max(count, 1u));
                float first = SUCCEEDED(line.text.layout->GetLineMetrics(metrics.data(), count, &count)) && count ? metrics[0].height
                                                                                                              : line.text.height;
                Circle(x + 4, y + line.y + first / 2, 2.2f, bulletRgb, alpha);
                Write(line.text, x + kBulletIndent, y + line.y, rgb, alpha);
            } else {
                Write(line.text, x, y + line.y, rgb, alpha);
            }
        }
    }
    // A small rounded label. Returns its width.
    float Badge(const std::wstring& label, float x, float y, Tone tone, bool draw = true) {
        Text text = MakeText(label, FBadge, 200, false);
        float w = text.width + 14;
        if (draw) {
            UINT32 rgb = tone == Tone::Normal ? kText2 : ToneColor(tone);
            Fill(Rect(x, y, w, text.height + 4), rgb, (text.height + 4) / 2, tone == Tone::Normal ? 0.14f : 0.16f);
            Write(text, x + 7, y + 2, tone == Tone::Normal ? 0xD4D4DA : rgb);
        }
        return w;
    }
    void FocusRing(const D2D1_RECT_F& r, float radius) {
        Stroke(D2D1::RectF(r.left - 1, r.top - 1, r.right + 1, r.bottom + 1), kAccent, radius + 1, 2);
    }
    bool Hot(int index) const { return index == hover || index == pressed; }
    bool Focused(int index) const { return focusVisible && index == focus; }
    int FindTarget(int ref) const {
        for (size_t i = 0; i < targets.size(); i++)
            if (targets[i].ref == ref) return (int)i;
        return -1;
    }

    D2D1_RECT_F OnScreen(const Target& t) const {
        if (!t.scrolls) return t.rect;
        return D2D1::RectF(t.rect.left, t.rect.top - scroll, t.rect.right, t.rect.bottom - scroll);
    }

    int HitTest(float x, float y) const {
        for (size_t i = 0; i < targets.size(); i++) {
            const Target& t = targets[i];
            if (t.scrolls && (y < viewTop || y >= viewBottom)) continue;
            if (Inside(OnScreen(t), x, y)) return (int)i;
        }
        return -1;
    }

    // Keeps the focused target in view.
    void ScrollTo(int index) {
        if (index < 0 || !targets[index].scrolls) return;
        const D2D1_RECT_F& r = targets[index].rect;
        float view = viewBottom - viewTop;
        if (r.top - scroll < viewTop + 8) scroll = r.top - viewTop - 8;
        if (r.bottom - scroll > viewTop + view - 8) scroll = r.bottom - viewTop - view + 8;
        scroll = std::max(0.0f, std::min(scroll, MaxScroll()));
    }

    void Invalidate() { if (window) InvalidateRect(window, nullptr, FALSE); }

    void Paint() {
        if (!gfx.ok) return;
        if (!target) {
            RECT client;
            GetClientRect(window, &client);
            D2D1_RENDER_TARGET_PROPERTIES properties = D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
            if (FAILED(gfx.d2d->CreateHwndRenderTarget(properties,
                                                       D2D1::HwndRenderTargetProperties(window, D2D1::SizeU(client.right, client.bottom)),
                                                       &target)))
                return;
            target->CreateSolidColorBrush(Color(kText), &brush);
            target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            OnTargetCreated();
        }
        target->BeginDraw();
        target->SetTransform(D2D1::Matrix3x2F::Identity());
        target->Clear(Color(kBackground));
        Draw();
        if (target->EndDraw() == (HRESULT)D2DERR_RECREATE_TARGET) DropTarget();
    }

    void DropTarget() {
        OnTargetLost();
        Release(brush);
        Release(target);
    }

    // Lays out again and resizes the window to fit.
    void Relayout(float maxHeight) {
        UINT focusId = focus >= 0 && focus < (int)targets.size() ? targets[focus].id : 0;
        int focusRef = focus >= 0 && focus < (int)targets.size() ? targets[focus].ref : -1;
        Layout(maxHeight);
        scroll = std::max(0.0f, std::min(scroll, MaxScroll()));
        focus = -1;
        for (size_t i = 0; i < targets.size() && focusRef >= 0; i++)
            if ((focusId && targets[i].id == focusId) || (!focusId && targets[i].ref == focusRef)) focus = (int)i;
        hover = pressed = -1;
    }

    void Resize(int x, int y) {
        int w = (int)(Px(width) + 0.5f), h = (int)(Px(height) + 0.5f);
        SetWindowPos(window, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
        if (target) target->Resize(D2D1::SizeU(w, h));
        Invalidate();
    }

    void MoveFocus(int step) {
        if (targets.empty()) return;
        focusVisible = true;
        if (focus < 0) focus = step > 0 ? 0 : (int)targets.size() - 1;
        else focus = (focus + step + (int)targets.size()) % (int)targets.size();
        ScrollTo(focus);
        Invalidate();
    }

    void Key(UINT key) {
        switch (key) {
        case VK_ESCAPE: Escape(); break;
        case VK_DOWN: case VK_RIGHT: MoveFocus(1); break;
        case VK_UP: case VK_LEFT: MoveFocus(-1); break;
        case VK_TAB: MoveFocus(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); break;
        case VK_HOME: if (!targets.empty()) { focus = 0; focusVisible = true; ScrollTo(0); Invalidate(); } break;
        case VK_RETURN: case VK_SPACE:
            if (focus >= 0) Activate(focus);
            break;
        }
    }

    LRESULT Handle(UINT message, WPARAM wParam, LPARAM lParam) {
        float x = (short)LOWORD(lParam) * 96.0f / dpi, y = (short)HIWORD(lParam) * 96.0f / dpi;
        switch (message) {
        case WM_PAINT: {
            PAINTSTRUCT paint;
            BeginPaint(window, &paint);
            Paint();
            EndPaint(window, &paint);
            return 0;
        }
        case WM_ERASEBKGND: return 1;
        case WM_SIZE:
            if (target) target->Resize(D2D1::SizeU(LOWORD(lParam), HIWORD(lParam)));
            return 0;
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, window, 0 };
            TrackMouseEvent(&track);
            int hit = HitTest(x, y);
            if (hit != hover) { hover = hit; Invalidate(); }
            return 0;
        }
        case WM_MOUSELEAVE:
            if (hover != -1) { hover = -1; Invalidate(); }
            return 0;
        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(LoadCursorW(nullptr, hover >= 0 ? IDC_HAND : IDC_ARROW));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN:
            pressed = HitTest(x, y);
            focusVisible = false;
            SetCapture(window);
            Invalidate();
            return 0;
        case WM_LBUTTONUP: {
            int was = pressed;
            pressed = -1;
            ReleaseCapture();
            Invalidate();
            if (was >= 0 && HitTest(x, y) == was) {
                focus = was;
                Activate(was);
            }
            return 0;
        }
        case WM_MOUSEWHEEL:
            scroll = std::max(0.0f, std::min(MaxScroll(), scroll - GET_WHEEL_DELTA_WPARAM(wParam) / 120.0f * 48));
            Invalidate();
            return 0;
        case WM_KEYDOWN:
            Key((UINT)wParam);
            return 0;
        case WM_GETDLGCODE:
            return DLGC_WANTALLKEYS;
        case WM_NCHITTEST: {
            POINT point = { (short)LOWORD(lParam), (short)HIWORD(lParam) };
            ScreenToClient(window, &point);
            LRESULT hit = HitTestNonClient(point.x * 96.0f / dpi, point.y * 96.0f / dpi);
            if (hit != HTCLIENT) return hit;
            break;
        }
        case WM_ACTIVATE:
            if (LOWORD(wParam) == WA_INACTIVE) OnDeactivate();
            return 0;
        case WM_DPICHANGED: {
            dpi = (float)HIWORD(wParam);
            DropTarget();
            const RECT* suggested = (const RECT*)lParam;
            Relayout(MaxHeightAt(suggested->left, suggested->top));
            Resize(suggested->left, suggested->top);
            return 0;
        }
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    // How tall the window may get on the screen at a point, in DIPs.
    float MaxHeightAt(int x, int y) const {
        MONITORINFO monitor = {};
        monitor.cbSize = sizeof monitor;
        POINT point = { x, y };
        GetMonitorInfoW(MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST), &monitor);
        return (monitor.rcWork.bottom - monitor.rcWork.top) * 96.0f / dpi - 24;
    }

    static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
        if (message == WM_NCCREATE) {
            auto* self = (Surface*)((CREATESTRUCTW*)lParam)->lpCreateParams;
            self->window = window;
            SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)self);
        }
        auto* self = (Surface*)GetWindowLongPtrW(window, GWLP_USERDATA);
        if (!self) return DefWindowProcW(window, message, wParam, lParam);
        if (message == WM_NCDESTROY) {
            self->DropTarget();
            self->window = nullptr;
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            return DefWindowProcW(window, message, wParam, lParam);
        }
        return self->Handle(message, wParam, lParam);
    }

    bool Create(const wchar_t* className, DWORD style, DWORD exStyle, const wchar_t* title, POINT spot) {
        WNDCLASSEXW windowClass = {};
        windowClass.cbSize = sizeof windowClass;
        if (!GetClassInfoExW(instance, className, &windowClass)) {
            windowClass.cbSize = sizeof windowClass;
            windowClass.lpfnWndProc = Proc;
            windowClass.hInstance = instance;
            windowClass.lpszClassName = className;
            windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            windowClass.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
            RegisterClassExW(&windowClass);
        }
        // created at its place, so it gets the DPI of that screen
        window = CreateWindowExW(exStyle, className, title, style, spot.x, spot.y, 1, 1, nullptr, nullptr, instance, this);
        if (!window) return false;
        dpi = (float)WindowDpi(window);
        StyleWindow(window);
        return true;
    }
};

// The app's icon as a Direct2D bitmap.
ID2D1Bitmap* IconBitmap(ID2D1RenderTarget* target, HINSTANCE instance, int size) {
    HICON icon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, 0);
    if (!icon) return nullptr;
    ICONINFO info = {};
    ID2D1Bitmap* bitmap = nullptr;
    if (GetIconInfo(icon, &info) && info.hbmColor) {
        std::vector<UINT32> pixels((size_t)size * size);
        BITMAPINFO format = {};
        format.bmiHeader.biSize = sizeof format.bmiHeader;
        format.bmiHeader.biWidth = size;
        format.bmiHeader.biHeight = -size;
        format.bmiHeader.biPlanes = 1;
        format.bmiHeader.biBitCount = 32;
        HDC screen = GetDC(nullptr);
        if (GetDIBits(screen, info.hbmColor, 0, size, pixels.data(), &format, DIB_RGB_COLORS) == (int)size) {
            bool alpha = false;
            for (UINT32 p : pixels) alpha |= (p >> 24) != 0;
            for (UINT32& p : pixels) {   // premultiplied, as Direct2D wants it
                UINT32 a = alpha ? p >> 24 : 255;
                UINT32 r = ((p >> 16) & 0xFF) * a / 255, g = ((p >> 8) & 0xFF) * a / 255, b = (p & 0xFF) * a / 255;
                p = (a << 24) | (r << 16) | (g << 8) | b;
            }
            target->CreateBitmap(D2D1::SizeU(size, size), pixels.data(), size * 4,
                                 D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)), &bitmap);
        }
        ReleaseDC(nullptr, screen);
    }
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    DestroyIcon(icon);
    return bitmap;
}

// ---------------------------------------------------------------- the panel

const float kPanelWidth = 380;
const float kHeaderHeight = 68;
const float kFooterHeight = 46;
const float kMargin = 12;        // around the cards
const float kPad = 14;           // inside a card row
const float kSubIndent = 10;     // rows under an expanded program
const float kSwitchWidth = 40, kSwitchHeight = 20;

bool IsCardRow(Kind kind) {
    return kind == Kind::Toggle || kind == Kind::Program || kind == Kind::Caption || kind == Kind::Choice || kind == Kind::Action;
}

class PanelWindow : public Surface {
public:
    HWND owner = nullptr;
    Panel panel;
    RECT icon = {};
    ID2D1Bitmap* appIcon = nullptr;
    uint64_t closedAt = 0;

    // Laid out items. Target refs are item indexes.
    struct Placed {
        D2D1_RECT_F box = {};       // the whole row
        D2D1_RECT_F button = {};    // Hero, Action: the button
        Text title, text, button_;
        Lines detail;
        float badgeX = 0, badgeY = 0;
        bool firstInCard = false, lastInCard = false;
    };
    std::vector<Placed> placed;
    struct Card { D2D1_RECT_F rect; };
    std::vector<Card> cards;
    Text headerTitle, headerStatus;
    struct FooterLink { Text text; D2D1_RECT_F rect; };
    std::vector<FooterLink> links;

    void OnTargetCreated() override {
        appIcon = IconBitmap(target, instance, (int)(Px(32) + 0.5f));
    }
    void OnTargetLost() override { Release(appIcon); }

    void Layout(float maxHeight) override {
        width = kPanelWidth;
        targets.clear();
        placed.clear();
        placed.resize(panel.items.size());
        cards.clear();
        links.clear();

        headerTitle = MakeText(panel.title, FHeader, width - 74 - 16, false);
        headerStatus = MakeText(panel.status, FSmall, width - 74 - 16 - 14);

        float cardLeft = kMargin, cardRight = width - kMargin;
        float y = kHeaderHeight + 4;
        viewTop = kHeaderHeight;
        float cardTop = 0;
        bool firstSection = true;
        for (size_t i = 0; i < panel.items.size(); i++) {
            const Item& item = panel.items[i];
            Placed& p = placed[i];
            bool card = IsCardRow(item.kind);
            bool prevCard = i > 0 && IsCardRow(panel.items[i - 1].kind);
            bool nextCard = i + 1 < panel.items.size() && IsCardRow(panel.items[i + 1].kind);
            if (card && !prevCard) cardTop = y;
            p.firstInCard = card && !prevCard;
            p.lastInCard = card && !nextCard;
            float left = cardLeft + kPad + (item.sub ? kSubIndent : 0), right = cardRight - kPad;
            float top = y;
            switch (item.kind) {
            case Kind::Link: continue;   // in the footer
            case Kind::Section: {
                y += firstSection ? 6 : 12;
                firstSection = false;
                p.title = MakeText(item.title, FSection, width - 2 * (kMargin + 4), false);
                p.box = Rect(kMargin + 4, y, width - 2 * (kMargin + 4), p.title.height);
                y += p.title.height + 7;
                break;
            }
            case Kind::Note: {
                bool boxed = item.tone == Tone::Warn;
                float inset = boxed ? 12 : 4;
                float textLeft = kMargin + inset + (boxed ? 16 : 0);
                p.text = MakeText(item.text, FSmall, cardRight - inset - textLeft);
                float h = p.text.height + (boxed ? 18 : 2);
                p.box = Rect(kMargin, y, cardRight - kMargin, h);
                y += h + 8;
                break;
            }
            case Kind::Hero: {
                float w = cardRight - cardLeft - 2 * kPad;
                y += kPad;
                p.title = MakeText(item.title, FRow, w, false);
                y += p.title.height + 3;
                p.text = MakeText(item.text, FBody, w);
                y += p.text.height + 12;
                p.button_ = MakeText(item.action, FButton, w - 32, false);
                p.button = Rect(cardLeft + kPad, y, p.button_.width + 32, 32);
                y += 32;
                p.detail = MakeLines(item.detail, FSmall, w, 3);
                if (!p.detail.lines.empty()) y += 10 + p.detail.height;
                y += kPad;
                p.box = D2D1::RectF(cardLeft, top, cardRight, y);
                if (item.id && item.enabled) targets.push_back({ p.button, true, (int)i, item.id });
                y += 10;
                break;
            }
            case Kind::Toggle: {
                float w = right - left - kSwitchWidth - 14;
                y += 12;
                p.title = MakeText(item.title, FRow, w);
                p.badgeX = left + p.title.width + 8;
                p.badgeY = y + 2;
                float bw = item.badge.empty() ? 0 : Badge(item.badge, 0, 0, item.tone, false);
                if (!item.badge.empty() && p.badgeX + bw > left + w) {   // no room after the title: under it
                    p.badgeX = left;
                    p.badgeY = y + p.title.height + 3;
                    y += 20;
                }
                y += p.title.height;
                p.text = MakeText(item.text, FBody, w);
                if (p.text) y += 3 + p.text.height;
                p.detail = MakeLines(item.detail, FSmall, w, 3);
                if (!p.detail.lines.empty()) y += 8 + p.detail.height;
                y += 12;
                p.box = D2D1::RectF(cardLeft, top, cardRight, y);
                if (item.id) targets.push_back({ p.box, true, (int)i, item.id });
                break;
            }
            case Kind::Program: {
                float w = right - left - 24;
                y += 11;
                p.title = MakeText(item.title, FRow, w, false);
                float bw = item.badge.empty() ? 0 : Badge(item.badge, 0, 0, item.tone, false);
                if (!item.badge.empty()) {
                    p.title = MakeText(item.title, FRow, w - bw - 8, false);
                    p.badgeX = left + p.title.width + 8;
                    p.badgeY = y + 2;
                }
                y += p.title.height;
                p.text = MakeText(item.text, FBody, w, false);
                if (p.text) y += 2 + p.text.height;
                y += 11;
                p.box = D2D1::RectF(cardLeft, top, cardRight, y);
                if (item.id) targets.push_back({ p.box, true, (int)i, item.id });
                break;
            }
            case Kind::Caption: {
                y += 2;
                p.text = MakeText(item.text, FSmall, right - left);
                y += p.text.height + 6;
                p.box = D2D1::RectF(cardLeft, top, cardRight, y);
                break;
            }
            case Kind::Choice: {
                float textLeft = left + 28;
                float w = right - textLeft;
                y += 8;
                p.title = MakeText(item.title, FChoice, w);
                y += p.title.height;
                p.text = MakeText(item.text, FSmall, w);
                if (p.text) y += 2 + p.text.height;
                y += 8;
                p.box = D2D1::RectF(cardLeft + 6, top, cardRight - 6, y);
                if (item.id && item.enabled) targets.push_back({ p.box, true, (int)i, item.id });
                break;
            }
            case Kind::Action: {
                y += 6;
                p.button_ = MakeText(item.action, FButton, right - left, false);
                p.button = Rect(left, y, p.button_.width + 28, 30);
                y += 30 + 12;
                p.box = D2D1::RectF(cardLeft, top, cardRight, y);
                if (item.id && item.enabled) targets.push_back({ p.button, true, (int)i, item.id });
                break;
            }
            }
            if (card && p.lastInCard) {
                cards.push_back({ D2D1::RectF(cardLeft, cardTop, cardRight, y) });
                y += 10;
            }
        }
        contentHeight = y + 4 - kHeaderHeight;

        // footer: text buttons, the last one at the right
        std::vector<size_t> linkItems;
        for (size_t i = 0; i < panel.items.size(); i++)
            if (panel.items[i].kind == Kind::Link) linkItems.push_back(i);
        bool footer = !linkItems.empty();
        float total = kHeaderHeight + contentHeight + (footer ? kFooterHeight : 0);
        height = std::min(total, maxHeight);
        viewBottom = height - (footer ? kFooterHeight : 0);
        float x = kMargin - 2;
        for (size_t n = 0; n < linkItems.size(); n++) {
            const Item& item = panel.items[linkItems[n]];
            FooterLink link;
            link.text = MakeText(item.title, FBody, 200, false);
            float w = link.text.width + 20, top = height - kFooterHeight + 8;
            bool last = n + 1 == linkItems.size() && linkItems.size() > 1;
            link.rect = last ? Rect(width - kMargin + 2 - w, top, w, kFooterHeight - 16) : Rect(x, top, w, kFooterHeight - 16);
            x += w + 2;
            targets.push_back({ link.rect, false, (int)(1000000 + n), item.id });
            links.push_back(std::move(link));
        }
        // keyboard order: top to bottom, footer last (already so)
    }

    void DrawHeader() {
        if (appIcon) target->DrawBitmap(appIcon, Rect(18, 18, 32, 32));
        Write(headerTitle, 62, 15, kText);
        UINT32 dot = ToneColor(panel.statusTone);
        float sy = 15 + headerTitle.height + 3;
        Circle(66, sy + 7.5f, 3.5f, dot);
        if (panel.statusTone == Tone::Good) Ring(66, sy + 7.5f, 6, dot, 1.5f, 0.35f);
        Write(headerStatus, 76, sy, panel.statusTone == Tone::Warn ? kWarn : kText2);
        Line(0, kHeaderHeight - 0.5f, width, kHeaderHeight - 0.5f, kSeparator);
    }

    void DrawSwitch(float x, float y, bool on, bool enabled, bool hot) {
        float alpha = enabled ? 1.0f : 0.4f;
        D2D1_RECT_F track = Rect(x, y, kSwitchWidth, kSwitchHeight);
        float r = kSwitchHeight / 2;
        if (on) {
            Fill(track, kAccent, r, alpha);
            Circle(x + kSwitchWidth - r, y + r, hot ? 7.0f : 6.0f, kOnAccent, alpha);
        } else {
            Fill(track, 0x2A2A30, r, alpha);
            Stroke(D2D1::RectF(track.left + 0.5f, track.top + 0.5f, track.right - 0.5f, track.bottom - 0.5f), 0x9A9AA6, r, 1, alpha);
            Circle(x + r, y + r, hot ? 6.0f : 5.0f, 0xC8C8D0, alpha);
        }
    }

    void DrawChevron(float x, float y, bool down, UINT32 rgb) {
        if (down) {
            Line(x - 4, y - 2, x, y + 2, rgb, 1.5f);
            Line(x, y + 2, x + 4, y - 2, rgb, 1.5f);
        } else {
            Line(x - 2, y - 4, x + 2, y, rgb, 1.5f);
            Line(x + 2, y, x - 2, y + 4, rgb, 1.5f);
        }
    }

    void DrawButton(const D2D1_RECT_F& r, const Text& label, bool primary, bool danger, bool hot, bool down, bool focused) {
        float radius = 6;
        if (primary) {
            Fill(r, kAccent, radius);
            if (hot) Fill(r, 0xFFFFFF, radius, down ? 0.0f : 0.10f);
            if (down) Fill(r, 0x000000, radius, 0.12f);
            Write(label, r.left + (r.right - r.left - label.width) / 2, r.top + (r.bottom - r.top - label.height) / 2, kOnAccent);
        } else {
            Fill(r, down ? kPressed : hot ? 0x3A3A43 : 0x303037, radius);
            Stroke(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), 0xFFFFFF, radius, 1, 0.06f);
            Write(label, r.left + (r.right - r.left - label.width) / 2, r.top + (r.bottom - r.top - label.height) / 2, danger ? kDanger : kText);
        }
        if (focused) FocusRing(r, radius);
    }

    void DrawItems() {
        for (const Card& card : cards) {
            Fill(card.rect, kCard, 8);
            Stroke(D2D1::RectF(card.rect.left + 0.5f, card.rect.top + 0.5f, card.rect.right - 0.5f, card.rect.bottom - 0.5f), kCardBorder, 8);
        }
        for (size_t i = 0; i < panel.items.size(); i++) {
            const Item& item = panel.items[i];
            const Placed& p = placed[i];
            int t = FindTarget((int)i);
            bool hot = t >= 0 && Hot(t), down = t >= 0 && t == pressed, focused = t >= 0 && Focused(t);
            float alpha = item.enabled ? 1.0f : 0.45f;
            float left = kMargin + kPad + (item.sub ? kSubIndent : 0), right = width - kMargin - kPad;
            if (IsCardRow(item.kind) && !p.firstInCard && !item.sub)
                Line(kMargin + 1, p.box.top, width - kMargin - 1, p.box.top, kSeparator);
            // row highlight, inset so it sits inside the card's rounded corners
            if ((item.kind == Kind::Toggle || item.kind == Kind::Program || item.kind == Kind::Choice) && (hot || focused)) {
                D2D1_RECT_F r = D2D1::RectF(p.box.left + 4, p.box.top + 4, p.box.right - 4, p.box.bottom - 4);
                if (hot) Fill(r, down ? kPressed : kHover, 6);
                if (focused) FocusRing(r, 6);
            }
            switch (item.kind) {
            case Kind::Link: break;
            case Kind::Section:
                Write(p.title, p.box.left, p.box.top, kText3);
                break;
            case Kind::Note:
                if (item.tone == Tone::Warn) {
                    Fill(p.box, kWarn, 8, 0.10f);
                    Stroke(p.box, kWarn, 8, 1, 0.25f);
                    Circle(p.box.left + 16, p.box.top + 9 + 8, 3, kWarn);
                    Write(p.text, p.box.left + 28, p.box.top + 9, 0xF5E6BF);
                } else {
                    Write(p.text, p.box.left + 4, p.box.top + 1, kText3);
                }
                break;
            case Kind::Hero: {
                Fill(p.box, kCard, 8);
                Stroke(D2D1::RectF(p.box.left + 0.5f, p.box.top + 0.5f, p.box.right - 0.5f, p.box.bottom - 0.5f), kCardBorder, 8);
                float x = p.box.left + kPad, y = p.box.top + kPad;
                Write(p.title, x, y, kText);
                y += p.title.height + 3;
                Write(p.text, x, y, kText2);
                DrawButton(p.button, p.button_, true, false, hot, down, focused);
                if (!p.detail.lines.empty()) WriteLines(p.detail, x, p.button.bottom + 10, kText3, kText3);
                break;
            }
            case Kind::Toggle: {
                float y = p.box.top + 12;
                Write(p.title, left, y, kText, alpha);
                if (!item.badge.empty()) Badge(item.badge, p.badgeX, p.badgeY, item.tone);
                float textY = std::max(y + p.title.height, p.badgeY > y + 4 ? p.badgeY + 17 : 0.0f) + 3;
                Write(p.text, left, textY, kText2, alpha);
                if (!p.detail.lines.empty()) WriteLines(p.detail, left, textY + p.text.height + 8, kText3, kText3, alpha);
                DrawSwitch(right - kSwitchWidth, y + (p.title.height - kSwitchHeight) / 2, item.on, item.enabled, hot);
                break;
            }
            case Kind::Program: {
                float y = p.box.top + 11;
                Write(p.title, left, y, kText);
                if (!item.badge.empty()) Badge(item.badge, p.badgeX, p.badgeY, item.tone);
                Write(p.text, left, y + p.title.height + 2, kText2);
                DrawChevron(right - 6, (p.box.top + p.box.bottom) / 2, item.on, kText2);
                break;
            }
            case Kind::Caption:
                Write(p.text, left, p.box.top + 2, kText3);
                break;
            case Kind::Choice: {
                float y = p.box.top + 8;
                float cx = left + 9, cy = y + p.title.height / 2;
                if (item.on) {
                    Circle(cx, cy, 9, kAccent, alpha);
                    Circle(cx, cy, hot ? 4.5f : 3.5f, kOnAccent, alpha);
                } else {
                    Ring(cx, cy, 8.5f, 0x9A9AA6, 1.2f, alpha);
                    if (hot) Circle(cx, cy, 4, 0x9A9AA6, 0.6f);
                }
                Write(p.title, left + 28, y, kText, alpha);
                Write(p.text, left + 28, y + p.title.height + 2, kText2, alpha);
                break;
            }
            case Kind::Action:
                DrawButton(p.button, p.button_, false, item.tone == Tone::Warn, hot, down, focused);
                break;
            }
        }
    }

    void DrawFooter() {
        if (links.empty()) return;
        float top = height - kFooterHeight;
        Fill(D2D1::RectF(0, top, width, height), kFooter);
        Line(0, top + 0.5f, width, top + 0.5f, kSeparator);
        for (size_t n = 0; n < links.size(); n++) {
            int t = FindTarget((int)(1000000 + n));
            const FooterLink& link = links[n];
            if (t >= 0 && Hot(t)) Fill(link.rect, t == pressed ? kPressed : kHover, 6);
            if (t >= 0 && Focused(t)) FocusRing(link.rect, 6);
            Write(link.text, link.rect.left + 10, link.rect.top + (link.rect.bottom - link.rect.top - link.text.height) / 2,
                  t >= 0 && Hot(t) ? kText : kText2);
        }
    }

    void Draw() override {
        target->PushAxisAlignedClip(D2D1::RectF(0, viewTop, width, viewBottom), D2D1_ANTIALIAS_MODE_ALIASED);
        target->SetTransform(D2D1::Matrix3x2F::Translation(0, -scroll));
        DrawItems();
        target->SetTransform(D2D1::Matrix3x2F::Identity());
        target->PopAxisAlignedClip();
        // a thin scroll bar when it does not all fit
        if (MaxScroll() > 0) {
            float view = viewBottom - viewTop;
            float bar = std::max(24.0f, view * view / contentHeight);
            float y = viewTop + (view - bar) * scroll / MaxScroll();
            Fill(Rect(width - 5, y + 2, 3, bar - 4), 0xFFFFFF, 1.5f, 0.25f);
        }
        DrawHeader();
        DrawFooter();
        // our own border on Windows 10, under the rounded one of Windows 11
        Stroke(D2D1::RectF(0.5f, 0.5f, width - 0.5f, height - 0.5f), kWindowBorder, 0);
    }

    void Activate(int index) override {
        if (index < 0 || index >= (int)targets.size()) return;
        UINT id = targets[index].id;
        if (id) PostMessageW(owner, WM_COMMAND, id, 0);
    }

    void Escape() override { Close(); }

    void OnDeactivate() override { Close(); }

    void Close() {
        if (!window || !IsWindowVisible(window)) return;
        closedAt = GetTickCount64();
        HWND closing = window;
        ShowWindow(closing, SW_HIDE);
        DestroyWindow(closing);
    }

    // Next to the tray icon, on the side away from the taskbar.
    void Place() {
        POINT anchor;
        if (icon.right > icon.left) anchor = { (icon.left + icon.right) / 2, (icon.top + icon.bottom) / 2 };
        else GetCursorPos(&anchor);
        MONITORINFO monitor = {};
        monitor.cbSize = sizeof monitor;
        GetMonitorInfoW(MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST), &monitor);
        RECT work = monitor.rcWork;
        int w = (int)(Px(width) + 0.5f), h = (int)(Px(height) + 0.5f), gap = (int)Px(12);
        int x = anchor.x - w / 2, y = anchor.y - h / 2;
        if (anchor.y >= work.bottom) y = work.bottom - gap - h;        // taskbar at the bottom
        else if (anchor.y < work.top) y = work.top + gap;              // at the top
        else if (anchor.x >= work.right) x = work.right - gap - w;     // at the right
        else if (anchor.x < work.left) x = work.left + gap;            // at the left
        else y = anchor.y - h - gap;                                   // not spot a taskbar: above the point
        x = std::max((int)work.left + gap, std::min(x, (int)work.right - gap - w));
        y = std::max((int)work.top + gap, std::min(y, (int)work.bottom - gap - h));
        Resize(x, y);
    }

    float MaxHeight() const {
        POINT anchor;
        if (icon.right > icon.left) anchor = { icon.left, icon.top };
        else GetCursorPos(&anchor);
        return std::min(720.0f, MaxHeightAt(anchor.x, anchor.y));
    }
};

PanelWindow* thePanel = nullptr;
uint64_t panelClosedAt = 0;

// ---------------------------------------------------------------- dialogs

const float kDialogWidth = 460;
const float kDialogPad = 24;
const float kDialogFooter = 64;

class DialogWindow : public Surface {
public:
    Dialog dialog;
    bool done = false, answer = false;
    Text title, yes, no;
    struct Block { Text heading; Lines lines; float y = 0; };
    std::vector<Block> blocks;
    D2D1_RECT_F yesRect = {}, noRect = {};

    void Layout(float maxHeight) override {
        width = kDialogWidth;
        targets.clear();
        blocks.clear();
        float textWidth = width - 2 * kDialogPad;
        float titleLeft = kDialogPad + 36 + 14;
        title = MakeText(dialog.title, FDialogTitle, width - titleLeft - kDialogPad);
        float y = kDialogPad + std::max(36.0f, title.height) + 14;
        bool first = true, afterHeading = false;
        for (const std::wstring& paragraph : Split(dialog.body, L"\n\n")) {
            if (paragraph.empty()) continue;
            Block block;
            if (paragraph.compare(0, 3, L"## ") == 0) {
                y += first ? 2 : 16;
                block.heading = MakeText(paragraph.substr(3), FDialogHeading, textWidth);
                block.y = y;
                y += block.heading.height + 4;
                afterHeading = true;
            } else {
                y += first || afterHeading ? 0 : 10;
                afterHeading = false;
                block.lines = MakeLines(paragraph, FDialogBody, textWidth, 5);
                block.y = y;
                y += block.lines.height;
            }
            first = false;
            blocks.push_back(std::move(block));
        }
        y += kDialogPad;
        viewTop = 0;
        contentHeight = y;
        height = std::min(y + kDialogFooter, maxHeight);
        viewBottom = height - kDialogFooter;

        yes = MakeText(dialog.yes, FButton, 200, false);
        no = MakeText(dialog.no, FButton, 200, false);
        float bh = 34, by = height - kDialogFooter + (kDialogFooter - bh) / 2;
        float yesW = std::max(110.0f, yes.width + 36), noW = std::max(110.0f, no.width + 36);
        float x = width - kDialogPad;
        if (no) {
            noRect = Rect(x - noW, by, noW, bh);
            x -= noW + 8;
        }
        yesRect = Rect(x - yesW, by, yesW, bh);
        targets.push_back({ yesRect, false, 1, 1 });
        if (no) targets.push_back({ noRect, false, 0, 2 });
    }

    void Draw() override {
        target->PushAxisAlignedClip(D2D1::RectF(0, viewTop, width, viewBottom), D2D1_ANTIALIAS_MODE_ALIASED);
        target->SetTransform(D2D1::Matrix3x2F::Translation(0, -scroll));
        // the symbol: an exclamation mark for a warning, an "i" otherwise
        UINT32 tone = dialog.warning ? kWarn : kAccent;
        float cx = kDialogPad + 18, cy = kDialogPad + 18;
        Circle(cx, cy, 18, tone, 0.16f);
        if (dialog.warning) {
            Line(cx, cy - 8, cx, cy + 2, tone, 2.6f);
            Circle(cx, cy + 8, 1.6f, tone);
        } else {
            Circle(cx, cy - 8, 1.6f, tone);
            Line(cx, cy - 2, cx, cy + 8, tone, 2.6f);
        }
        float titleLeft = kDialogPad + 36 + 14;
        Write(title, titleLeft, kDialogPad + std::max(0.0f, (36 - title.height) / 2), kText);
        for (const Block& block : blocks) {
            if (block.heading) Write(block.heading, kDialogPad, block.y, kText);
            else WriteLines(block.lines, kDialogPad, block.y, kBodyText, tone);
        }
        target->SetTransform(D2D1::Matrix3x2F::Identity());
        target->PopAxisAlignedClip();
        if (MaxScroll() > 0) {
            float view = viewBottom - viewTop;
            float bar = std::max(24.0f, view * view / contentHeight);
            float y = viewTop + (view - bar) * scroll / MaxScroll();
            Fill(Rect(width - 5, y + 2, 3, bar - 4), 0xFFFFFF, 1.5f, 0.25f);
        }
        float top = height - kDialogFooter;
        Fill(D2D1::RectF(0, top, width, height), kFooter);
        Line(0, top + 0.5f, width, top + 0.5f, kSeparator);
        for (size_t i = 0; i < targets.size(); i++) {
            bool isYes = targets[i].ref == 1;
            const D2D1_RECT_F& r = targets[i].rect;
            const Text& label = isYes ? yes : no;
            bool hot = Hot((int)i), down = (int)i == pressed;
            if (isYes) {
                Fill(r, kAccent, 6);
                if (hot && !down) Fill(r, 0xFFFFFF, 6, 0.10f);
                if (down) Fill(r, 0x000000, 6, 0.12f);
            } else {
                Fill(r, down ? kPressed : hot ? 0x3A3A43 : 0x303037, 6);
                Stroke(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), 0xFFFFFF, 6, 1, 0.06f);
            }
            Write(label, r.left + (r.right - r.left - label.width) / 2, r.top + (r.bottom - r.top - label.height) / 2, isYes ? kOnAccent : kText);
            if (Focused((int)i)) FocusRing(r, 6);
        }
        Stroke(D2D1::RectF(0.5f, 0.5f, width - 0.5f, height - 0.5f), kWindowBorder, 0);
    }

    void Activate(int index) override {
        done = true;
        answer = targets[index].ref == 1;
    }
    void Escape() override {
        done = true;
        answer = dialog.no.empty();
    }
    // Anything but a button moves the window, as a title bar would.
    LRESULT HitTestNonClient(float x, float y) override {
        if (y >= height - kDialogFooter) {
            for (const Target& t : targets)
                if (Inside(t.rect, x, y)) return HTCLIENT;
            return HTCAPTION;
        }
        return y < kDialogPad + 40 ? HTCAPTION : HTCLIENT;
    }
};

}  // namespace

// ---------------------------------------------------------------- public

bool OpenPanel(HWND owner, HINSTANCE instance, const Panel& panel, const RECT& icon) {
    if (PanelOpen()) {
        RefreshPanel(panel);
        SetForegroundWindow(thePanel->window);
        return true;
    }
    if (!GraphicsAcquire()) return false;
    if (thePanel && thePanel->window) DestroyWindow(thePanel->window);   // closed, but not gone yet
    delete thePanel;
    thePanel = new PanelWindow();
    thePanel->owner = owner;
    thePanel->instance = instance;
    thePanel->panel = panel;
    thePanel->icon = icon;
    POINT spot;
    if (icon.right > icon.left) spot = { icon.left, icon.top };
    else GetCursorPos(&spot);
    if (!thePanel->Create(L"VrrDeflickerPanel", WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_TOPMOST, L"VRR De-Flickerer", spot)) {
        delete thePanel;
        thePanel = nullptr;
        return false;
    }
    thePanel->Relayout(thePanel->MaxHeight());
    thePanel->Place();
    ShowWindow(thePanel->window, SW_SHOW);
    SetForegroundWindow(thePanel->window);
    SetFocus(thePanel->window);
    return true;
}

void RefreshPanel(const Panel& panel) {
    if (!PanelOpen()) return;
    thePanel->panel = panel;
    thePanel->Relayout(thePanel->MaxHeight());
    thePanel->Place();
}

void ClosePanel() {
    if (PanelOpen()) thePanel->Close();
}

// Open means shown: a closed panel is hidden at once, even if its window takes a moment to go.
bool PanelOpen() {
    if (thePanel && !thePanel->window) {   // gone: let go of what it used
        panelClosedAt = thePanel->closedAt;
        delete thePanel;
        thePanel = nullptr;
    }
    return thePanel && IsWindowVisible(thePanel->window);
}

bool PanelJustClosed() {
    PanelOpen();
    uint64_t closed = thePanel ? thePanel->closedAt : panelClosedAt;
    return closed && GetTickCount64() - closed < 500;
}

void PanelKey(UINT key) {
    if (PanelOpen()) thePanel->Key(key);
}

bool RunDialog(HINSTANCE instance, const Dialog& content) {
    if (!GraphicsAcquire()) {   // no Direct2D: the plain Windows message box
        std::wstring text = content.title + L"\n\n" + content.body;
        UINT type = MB_SETFOREGROUND | (content.no.empty() ? MB_OK : MB_YESNO) | (content.warning ? MB_ICONWARNING : MB_ICONINFORMATION);
        int result = MessageBoxW(nullptr, text.c_str(), L"VRR De-Flickerer", type);
        return result == IDOK || result == IDYES;
    }
    DialogWindow dialog;
    dialog.dialog = content;
    dialog.instance = instance;
    POINT cursor;
    GetCursorPos(&cursor);
    MONITORINFO monitor = {};
        monitor.cbSize = sizeof monitor;
    GetMonitorInfoW(MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;
    POINT center = { (work.left + work.right) / 2, (work.top + work.bottom) / 2 };
    if (!dialog.Create(L"VrrDeflickerDialog", WS_POPUP | WS_SYSMENU, WS_EX_APPWINDOW, L"VRR De-Flickerer", center)) return false;
    dialog.Relayout(dialog.MaxHeightAt(center.x, center.y) - 40);
    // the default button: "no" for a warning, so Enter alone changes nothing
    dialog.focus = content.warning && !content.no.empty() ? dialog.FindTarget(0) : dialog.FindTarget(1);
    int w = (int)(dialog.Px(dialog.width) + 0.5f), h = (int)(dialog.Px(dialog.height) + 0.5f);
    dialog.Resize(center.x - w / 2, center.y - h / 2);
    ShowWindow(dialog.window, SW_SHOW);
    SetForegroundWindow(dialog.window);
    SetFocus(dialog.window);

    MSG message;
    while (!dialog.done && dialog.window) {
        BOOL got = GetMessageW(&message, nullptr, 0, 0);
        if (got <= 0) {
            if (got == 0) PostQuitMessage((int)message.wParam);   // for the main loop
            break;
        }
        // keys go to the dialog wherever the focus is in this thread
        if (message.message == WM_KEYDOWN && message.hwnd != dialog.window && GetForegroundWindow() == dialog.window) message.hwnd = dialog.window;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    bool answer = dialog.done && dialog.answer;
    if (dialog.window) DestroyWindow(dialog.window);
    return answer;
}

}  // namespace ui

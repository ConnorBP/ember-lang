#if defined(_WIN32)
#include "host_platform.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>

#include <chrono>

namespace hostp {

namespace {
bool g_map = false;
bool g_init = false;
const wchar_t* kClass = L"FpHostParent";
LRESULT CALLBACK parentProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcW(h, m, w, l); }
HWND childOf(void* parent) { return GetWindow(static_cast<HWND>(parent), GW_CHILD); }
}

bool init(bool mapWindows) {
    g_map = mapWindows;
    if (!g_init) {
        WNDCLASSEXW wc {};
        wc.cbSize = sizeof wc; wc.lpfnWndProc = parentProc; wc.hInstance = GetModuleHandleW(nullptr); wc.lpszClassName = kClass;
        wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        g_init = true;
    }
    return true;
}
void shutdown() {}

void* createParent(int w, int h) {
    HWND p = CreateWindowExW(0, kClass, L"host", WS_POPUP | WS_CLIPCHILDREN, 20, 20, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (p && g_map) ShowWindow(p, SW_SHOWNOACTIVATE);
    return p;
}
void destroyParent(void* p) { if (p) DestroyWindow(static_cast<HWND>(p)); }
void resizeParent(void* p, int w, int h) { SetWindowPos(static_cast<HWND>(p), nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE); }

void pump(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    do {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
        Sleep(2);
    } while (std::chrono::steady_clock::now() < end);
}

Steinberg::FUnknown* runLoop() { return nullptr; }

int childCount(void* parent) {
    int n = 0;
    for (HWND c = GetWindow(static_cast<HWND>(parent), GW_CHILD); c; c = GetWindow(c, GW_HWNDNEXT)) ++n;
    return n;
}

void mouseMove(void* parent, int x, int y) {
    if (HWND c = childOf(parent)) SendMessageW(c, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
}
void mouseButton(void* parent, int x, int y, int button, bool down, int clickCount) {
    HWND c = childOf(parent); if (!c) return;
    const bool left = button == 1;
    UINT msg = left ? (down ? (clickCount >= 2 ? WM_LBUTTONDBLCLK : WM_LBUTTONDOWN) : WM_LBUTTONUP) : (down ? WM_RBUTTONDOWN : WM_RBUTTONUP);
    SendMessageW(c, msg, down ? (left ? MK_LBUTTON : MK_RBUTTON) : 0, MAKELPARAM(x, y));
}
bool mouseWheel(void* parent, int x, int y, int notches) {
    HWND c = childOf(parent); if (!c) return false;
    POINT p {x, y}; ClientToScreen(c, &p);
    SendMessageW(c, WM_MOUSEWHEEL, MAKEWPARAM(0, short(notches * WHEEL_DELTA)), MAKELPARAM(p.x, p.y));
    return true;
}

bool capture(void* parent, std::vector<std::uint32_t>& rgb, int& w, int& h) {
    HWND c = childOf(parent); if (!c) return false;
    RECT r; GetClientRect(c, &r); w = r.right; h = r.bottom;
    if (w <= 0 || h <= 0) return false;
    HDC dc = GetDC(c);
    HDC mem = CreateCompatibleDC(dc);
    BITMAPINFO bi {};
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = w; bi.bmiHeader.biHeight = -h; bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        ok = PrintWindow(c, mem, 0) != 0;          // asks the window to paint itself: the plugin's real paint path
        if (ok) { rgb.assign(static_cast<std::uint32_t*>(bits), static_cast<std::uint32_t*>(bits) + std::size_t(w) * std::size_t(h)); for (auto& p : rgb) p &= 0xFFFFFF; }
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(mem); ReleaseDC(c, dc);
    return ok;
}

unsigned guiObjects() {
    return GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) + GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
}
std::size_t heapBytes() {
    PROCESS_MEMORY_COUNTERS_EX pc {};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pc), sizeof pc)) return 0;
    return pc.PrivateUsage;
}
std::size_t heapSlack(int) { return 6u << 20; }       // private bytes move in pages; a real leak per cycle is far above this
int xErrorCount() { return 0; }
int droppedEvents() { return 0; }
bool memoryIsAuthoritative() { return true; }
std::string describe() { return std::string("Win32 (parent ") + (g_map ? "shown" : "hidden") + ")"; }

} // namespace hostp
#endif

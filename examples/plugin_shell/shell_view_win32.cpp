// shell_view_win32.cpp - the Windows window: a child window of the host's HWND, drawn with SetDIBitsToDevice, with a
// SetTimer tick. The class is registered with this module's own handle under a name no other copy can share.
#if defined(_WIN32)
#include "shell_view.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace shell {

namespace {

int g_classRefs = 0;
wchar_t g_className[64];

HMODULE thisModule() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&thisModule), &m);
    return m;
}

class Win32Backend;
LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);

int modsNow() {
    int m = 0;
    if (GetKeyState(VK_SHIFT) & 0x8000) m |= Screen::kShift;
    if (GetKeyState(VK_CONTROL) & 0x8000) m |= Screen::kCtrl;
    if (GetKeyState(VK_MENU) & 0x8000) m |= Screen::kAlt;
    return m;
}

class Win32Backend final : public Backend {
public:
    ~Win32Backend() override { detach(); }

    bool attach(void* parent, ShellView& view, int w, int h) override {
        view_ = &view;
        HMODULE mod = thisModule();
        if (g_classRefs == 0) {
            std::swprintf(g_className, 64, L"CinderboxView_%p", static_cast<void*>(mod));
            WNDCLASSEXW wc {};
            wc.cbSize = sizeof wc;
            wc.style = CS_DBLCLKS;
            wc.lpfnWndProc = wndProc;
            wc.hInstance = mod;
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            wc.lpszClassName = g_className;
            if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        }
        ++g_classRefs;
        classHeld_ = true;
        hwnd_ = CreateWindowExW(0, g_className, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN, 0, 0, w, h,
                                static_cast<HWND>(parent), nullptr, mod, nullptr);
        if (!hwnd_) { releaseClass(); return false; }
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        SetTimer(hwnd_, 1, 16, nullptr);
        return true;
    }

    void detach() override {
        if (hwnd_) {
            KillTimer(hwnd_, 1);
            if (GetCapture() == hwnd_) ReleaseCapture();
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
        view_ = nullptr;
        releaseClass();
    }

    void resize(int w, int h) override {
        if (hwnd_) SetWindowPos(hwnd_, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    void present(const std::uint32_t* px, int w, int h) override {
        if (!hwnd_) return;
        last_ = px; lw_ = w; lh_ = h;
        HDC dc = GetDC(hwnd_);
        blit(dc);
        ReleaseDC(hwnd_, dc);
    }

    void blit(HDC dc) {
        if (!last_) return;
        BITMAPINFO bi {};
        bi.bmiHeader.biSize = sizeof bi.bmiHeader;
        bi.bmiHeader.biWidth = lw_;
        bi.bmiHeader.biHeight = -lh_;               // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        SetDIBitsToDevice(dc, 0, 0, DWORD(lw_), DWORD(lh_), 0, 0, 0, UINT(lh_), last_, &bi, DIB_RGB_COLORS);
    }

    LRESULT handle(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        switch (msg) {
        case WM_ERASEBKGND: return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(h, &ps);
            if (view_) { view_->expose(); blit(dc); }
            EndPaint(h, &ps);
            return 0;
        }
        case WM_TIMER: if (view_) view_->tick(); return 0;
        case WM_MOUSEMOVE: {
            if (!tracking_) { TRACKMOUSEEVENT t {sizeof t, TME_LEAVE, h, 0}; TrackMouseEvent(&t); tracking_ = true; }
            if (view_) view_->mouseMove(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), int(wp & MK_LBUTTON ? Screen::kLeft : 0) | int(wp & MK_RBUTTON ? Screen::kRight : 0), modsNow());
            return 0;
        }
        case WM_MOUSELEAVE: tracking_ = false; if (view_) view_->pointerLeft(); return 0;
        case WM_LBUTTONDOWN: case WM_LBUTTONDBLCLK: case WM_RBUTTONDOWN: case WM_RBUTTONDBLCLK: {
            SetCapture(h);
            const bool left = msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK;
            if (view_) view_->mouseDown(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), left ? Screen::kLeft : Screen::kRight, modsNow(), msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDBLCLK);
            return 0;
        }
        case WM_LBUTTONUP: case WM_RBUTTONUP: {
            if (GetCapture() == h && !(wp & (MK_LBUTTON | MK_RBUTTON))) ReleaseCapture();
            if (view_) view_->mouseUp(GET_X_LPARAM(lp), GET_Y_LPARAM(lp), msg == WM_LBUTTONUP ? Screen::kLeft : Screen::kRight, modsNow());
            return 0;
        }
        case WM_CAPTURECHANGED:
            return 0;
        case WM_MOUSEWHEEL: {
            POINT p {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(h, &p);                  // the wheel reports screen coordinates
            if (view_) view_->wheelAt(p.x, p.y, float(GET_WHEEL_DELTA_WPARAM(wp)) / float(WHEEL_DELTA), modsNow());
            return 0;
        }
        default: break;
        }
        return DefWindowProcW(h, msg, wp, lp);
    }

private:
    void releaseClass() {
        if (!classHeld_) return;
        classHeld_ = false;
        if (--g_classRefs == 0) UnregisterClassW(g_className, thisModule());
    }
    HWND hwnd_ {nullptr};
    ShellView* view_ {nullptr};
    const std::uint32_t* last_ {nullptr};
    int lw_ {0}, lh_ {0};
    bool tracking_ {false};
    bool classHeld_ {false};
};

LRESULT CALLBACK wndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    auto* b = reinterpret_cast<Win32Backend*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    if (b) return b->handle(h, msg, wp, lp);
    return DefWindowProcW(h, msg, wp, lp);
}

} // namespace

std::unique_ptr<Backend> makeBackend() { return std::make_unique<Win32Backend>(); }
const char* platformTypeName() { return kPlatformType::HWND; }

} // namespace shell
#endif

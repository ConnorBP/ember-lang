// shell_view_x11.cpp - the Linux window: a child of the host's X11 window, drawn with XPutImage. Events and the
// 60 Hz tick come through the host's own run loop (IRunLoop), so no thread is started.
#if defined(__linux__)
#include "shell_view.hpp"

#include <X11/Xlib.h>
#include <X11/Xutil.h>

#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace shell {

namespace {

class X11Backend final : public Backend, public Linux::IEventHandler, public Linux::ITimerHandler {
public:
    ~X11Backend() override { detach(); }

    // The handlers are owned by the backend; the host never keeps them past unregister.
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (!obj) return kInvalidArgument;
        if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, Linux::IEventHandler::iid.data)) { *obj = static_cast<Linux::IEventHandler*>(this); return kResultOk; }
        if (iidEqual(iid, Linux::ITimerHandler::iid.data)) { *obj = static_cast<Linux::ITimerHandler*>(this); return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1; }
    uint32 PLUGIN_API release() override { return 1; }

    bool attach(void* parent, ShellView& view, int w, int h) override {
        view_ = &view;
        dpy_ = XOpenDisplay(nullptr);
        if (!dpy_) return false;
        const Window parentWin = static_cast<Window>(reinterpret_cast<std::uintptr_t>(parent));
        const int screen = DefaultScreen(dpy_);
        win_ = XCreateSimpleWindow(dpy_, parentWin, 0, 0, unsigned(w), unsigned(h), 0, 0, BlackPixel(dpy_, screen));
        if (!win_) { XCloseDisplay(dpy_); dpy_ = nullptr; return false; }
        XSelectInput(dpy_, win_, ExposureMask | ButtonPressMask | ButtonReleaseMask | PointerMotionMask | LeaveWindowMask | EnterWindowMask);
        XMapWindow(dpy_, win_);
        gc_ = XCreateGC(dpy_, win_, 0, nullptr);
        w_ = w; h_ = h;
        XSync(dpy_, False);                         // the window exists on the server before we return: another connection (the host's) may use it at once
        registerLoop();
        return true;
    }

    void detach() override {
        unregisterLoop();
        if (dpy_) {
            if (gc_) XFreeGC(dpy_, gc_);
            if (win_) XDestroyWindow(dpy_, win_);
            XSync(dpy_, False);                     // the window is gone for everyone before we return, so the host never sees a stale child
            XCloseDisplay(dpy_);
        }
        dpy_ = nullptr; win_ = 0; gc_ = nullptr; view_ = nullptr;
    }

    void resize(int w, int h) override {
        w_ = w; h_ = h;
        if (dpy_ && win_) { XResizeWindow(dpy_, win_, unsigned(w), unsigned(h)); XFlush(dpy_); }
    }

    void present(const std::uint32_t* px, int w, int h) override {
        if (!dpy_ || !win_) return;
        XImage* img = XCreateImage(dpy_, DefaultVisual(dpy_, DefaultScreen(dpy_)), unsigned(DefaultDepth(dpy_, DefaultScreen(dpy_))), ZPixmap, 0,
                                   const_cast<char*>(reinterpret_cast<const char*>(px)), unsigned(w), unsigned(h), 32, 0);
        if (!img) return;
        XPutImage(dpy_, win_, gc_, img, 0, 0, 0, 0, unsigned(w), unsigned(h));
        img->data = nullptr;                        // the pixels are the view's
        XDestroyImage(img);
        XFlush(dpy_);
    }

    void setFrame(IPlugFrame* f) override {
        frame_ = f;
        if (dpy_) registerLoop();
    }

    // IEventHandler / ITimerHandler
    void PLUGIN_API onFDIsSet(Linux::FileDescriptor) override { pump(); }
    void PLUGIN_API onTimer() override { pump(); if (view_) view_->tick(); }

private:
    void registerLoop() {
        if (registered_ || !frame_ || !dpy_) return;
        Linux::IRunLoop* rl = nullptr;
        if (frame_->queryInterface(Linux::IRunLoop::iid.data, reinterpret_cast<void**>(&rl)) != kResultOk || !rl) return;
        rl->registerEventHandler(static_cast<Linux::IEventHandler*>(this), ConnectionNumber(dpy_));
        rl->registerTimer(static_cast<Linux::ITimerHandler*>(this), 16);
        loop_ = rl;                                 // queryInterface added a reference; kept until unregister
        registered_ = true;
    }
    void unregisterLoop() {
        if (loop_) {
            loop_->unregisterEventHandler(static_cast<Linux::IEventHandler*>(this));
            loop_->unregisterTimer(static_cast<Linux::ITimerHandler*>(this));
            loop_->release();
        }
        loop_ = nullptr; registered_ = false;
    }

    static int mods(unsigned state) {
        int m = 0;
        if (state & ShiftMask) m |= Screen::kShift;
        if (state & ControlMask) m |= Screen::kCtrl;
        if (state & Mod1Mask) m |= Screen::kAlt;
        return m;
    }
    static int buttons(unsigned state) {
        int b = 0;
        if (state & Button1Mask) b |= Screen::kLeft;
        if (state & Button2Mask) b |= Screen::kMiddle;
        if (state & Button3Mask) b |= Screen::kRight;
        return b;
    }

    void pump() {
        if (!dpy_) return;
        while (dpy_ && XPending(dpy_) > 0) {
            XEvent e;
            XNextEvent(dpy_, &e);
            if (!view_) continue;
            switch (e.type) {
            case Expose: view_->expose(); break;
            case MotionNotify: view_->mouseMove(e.xmotion.x, e.xmotion.y, buttons(e.xmotion.state), mods(e.xmotion.state)); break;
            case LeaveNotify: view_->pointerLeft(); break;
            case EnterNotify: view_->mouseMove(e.xcrossing.x, e.xcrossing.y, buttons(e.xcrossing.state), mods(e.xcrossing.state)); break;
            case ButtonPress: {
                const XButtonEvent& b = e.xbutton;
                if (b.button == 4 || b.button == 5) { view_->wheelAt(b.x, b.y, b.button == 4 ? 1.0f : -1.0f, mods(b.state)); break; }
                const int btn = b.button == 1 ? Screen::kLeft : b.button == 3 ? Screen::kRight : Screen::kMiddle;
                const bool dbl = btn == lastBtn_ && b.time - lastTime_ < 400 && std::abs(b.x - lastX_) < 4 && std::abs(b.y - lastY_) < 4;
                lastBtn_ = dbl ? 0 : btn; lastTime_ = b.time; lastX_ = b.x; lastY_ = b.y;
                view_->mouseDown(b.x, b.y, btn, mods(b.state), dbl);
                break;
            }
            case ButtonRelease: {
                const XButtonEvent& b = e.xbutton;
                if (b.button == 4 || b.button == 5) break;
                view_->mouseUp(b.x, b.y, b.button == 1 ? Screen::kLeft : b.button == 3 ? Screen::kRight : Screen::kMiddle, mods(b.state));
                break;
            }
            default: break;
            }
        }
    }

    Display* dpy_ {nullptr};
    Window win_ {0};
    GC gc_ {nullptr};
    ShellView* view_ {nullptr};
    IPlugFrame* frame_ {nullptr};
    Linux::IRunLoop* loop_ {nullptr};
    bool registered_ {false};
    int w_ {0}, h_ {0};
    int lastBtn_ {0}, lastX_ {0}, lastY_ {0};
    Time lastTime_ {0};
};

} // namespace

std::unique_ptr<Backend> makeBackend() { return std::make_unique<X11Backend>(); }
const char* platformTypeName() { return kPlatformType::X11EmbedWindowID; }

} // namespace shell
#endif

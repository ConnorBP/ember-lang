#if defined(__linux__)
#include "host_platform.hpp"

#include <memory>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <malloc.h>
#include <sys/select.h>
#include <sys/time.h>

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace hostp {
using namespace Steinberg;

namespace {

Display* g_dpy = nullptr;
bool g_map = false;

// The host's run loop: file descriptors and timers the plugin registers (what a Linux host owes the view).
class RunLoop final : public Linux::IRunLoop {
public:
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, Linux::IRunLoop::iid.data)) { *obj = static_cast<Linux::IRunLoop*>(this); return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 2; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* h, Linux::FileDescriptor fd) override { fds.push_back({h, fd}); return kResultOk; }
    tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* h) override {
        fds.erase(std::remove_if(fds.begin(), fds.end(), [&](auto& e) { return e.h == h; }), fds.end());
        return kResultOk;
    }
    tresult PLUGIN_API registerTimer(Linux::ITimerHandler* h, Linux::TimerInterval ms) override { timers.push_back({h, ms, now()}); return kResultOk; }
    tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* h) override {
        timers.erase(std::remove_if(timers.begin(), timers.end(), [&](auto& e) { return e.h == h; }), timers.end());
        return kResultOk;
    }
    static std::uint64_t now() {
        return std::uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    }
    struct Fd { Linux::IEventHandler* h; int fd; };
    struct Timer { Linux::ITimerHandler* h; std::uint64_t ms, last; };
    std::vector<Fd> fds;
    std::vector<Timer> timers;
    void run(int ms) {
        const std::uint64_t end = now() + std::uint64_t(ms);
        do {
            fd_set set; FD_ZERO(&set);
            int maxfd = -1;
            for (auto& f : fds) { FD_SET(f.fd, &set); maxfd = std::max(maxfd, f.fd); }
            timeval tv {0, 4000};
            if (maxfd >= 0 && select(maxfd + 1, &set, nullptr, nullptr, &tv) > 0) {
                auto copy = fds;
                for (auto& f : copy) if (FD_ISSET(f.fd, &set)) f.h->onFDIsSet(f.fd);
            } else if (maxfd < 0) { timeval t2 {0, 4000}; select(0, nullptr, nullptr, nullptr, &t2); }
            auto tcopy = timers;
            for (auto& t : tcopy) {
                const std::uint64_t n = now();
                for (auto& real : timers) if (real.h == t.h && n - real.last >= real.ms) { real.last = n; real.h->onTimer(); break; }
            }
        } while (now() < end);
    }
};
RunLoop g_loop;

} // namespace

static Window g_lastParent;
namespace {
struct SendRec { unsigned long serial; Window w; Window parent; const char* what; };
SendRec g_sends[16]; int g_sendN = 0;
const char* g_what = "init";
bool g_sync = false;
int g_xErrors = 0;
int g_dropped = 0;
int onXError(Display* d, XErrorEvent* e) {
    // an injected pointer event to a window that is already gone (the other side closed it a moment before the server
    // read our request) is the test's own race, not a protocol error of the plugin
    if (e->request_code == 25 && e->error_code == BadWindow) { ++g_dropped; return 0; }
    ++g_xErrors;
    char text[120] = "";
    XGetErrorText(d, e->error_code, text, sizeof text);
    std::fprintf(stderr, "X protocol error (host call %s): %s, request %d.%d, resource 0x%lx, serial %lu\n", g_what, text, int(e->request_code), int(e->minor_code), e->resourceid, e->serial);
    for (int i = 0; i < 16; ++i) { const SendRec& r = g_sends[i]; if (r.serial == e->serial) std::fprintf(stderr, "  it was a %s to window 0x%lx (child of 0x%lx)\n", r.what, r.w, r.parent); }
    return 0;                       // go on: the count is a test result, not a crash
}
}
int xErrorCount() { return g_xErrors; }
int droppedEvents() { return g_dropped; }

bool init(bool mapWindows) {
    g_map = mapWindows;
    XSetErrorHandler(onXError);
    if (std::getenv("FP_X11_SYNC")) g_sync = true;
    g_dpy = XOpenDisplay(nullptr);
    if (g_dpy && g_sync) XSynchronize(g_dpy, True);
    return g_dpy != nullptr;
}
void shutdown() { if (g_dpy) { XCloseDisplay(g_dpy); g_dpy = nullptr; } }

void* createParent(int w, int h) {
    g_what = "createParent";
    const int s = DefaultScreen(g_dpy);
    Window win = XCreateSimpleWindow(g_dpy, RootWindow(g_dpy, s), 20, 20, unsigned(w), unsigned(h), 0, 0, BlackPixel(g_dpy, s));
    if (g_map) XMapWindow(g_dpy, win);          // by default the parent is never mapped: nothing appears on a real screen
    XSync(g_dpy, False);                        // it must exist on the server before the plugin's own connection uses it as a parent
    return reinterpret_cast<void*>(std::uintptr_t(win));
}
void destroyParent(void* p) {
    g_what = "destroyParent"; XDestroyWindow(g_dpy, Window(reinterpret_cast<std::uintptr_t>(p))); XSync(g_dpy, False); }
void resizeParent(void* p, int w, int h) { XResizeWindow(g_dpy, Window(reinterpret_cast<std::uintptr_t>(p)), unsigned(w), unsigned(h)); XFlush(g_dpy); }
void pump(int ms) {
    g_what = "pump"; XFlush(g_dpy); g_loop.run(ms); }
FUnknown* runLoop() { return std::addressof(g_loop); }

static Window childOf(void* parent) {
    g_lastParent = Window(reinterpret_cast<std::uintptr_t>(parent));
    Window root {}, par {}; Window* kids {}; unsigned n = 0;
    Window r = 0;
    if (XQueryTree(g_dpy, Window(reinterpret_cast<std::uintptr_t>(parent)), &root, &par, &kids, &n) && n > 0) r = kids[n - 1];
    if (kids) XFree(kids);
    return r;
}
int childCount(void* parent) {
    Window root {}, par {}; Window* kids {}; unsigned n = 0;
    XQueryTree(g_dpy, Window(reinterpret_cast<std::uintptr_t>(parent)), &root, &par, &kids, &n);
    if (kids) XFree(kids);
    return int(n);
}

static void send(Window w, XEvent& e, long mask) {
    g_sends[g_sendN++ & 15] = {NextRequest(g_dpy), w, g_lastParent, g_what};
    XSendEvent(g_dpy, w, False, mask, &e); XSync(g_dpy, False);
}

void mouseMove(void* parent, int x, int y) {
    g_what = "mouseMove";
    Window w = childOf(parent); if (!w) return;
    XEvent e; std::memset(&e, 0, sizeof e);
    e.type = MotionNotify; e.xmotion.display = g_dpy; e.xmotion.window = w; e.xmotion.x = x; e.xmotion.y = y; e.xmotion.state = 0;
    e.xmotion.time = CurrentTime;
    send(w, e, PointerMotionMask);
}
void mouseButton(void* parent, int x, int y, int button, bool down, int) {
    g_what = down ? "mouseButton down" : "mouseButton up";
    Window w = childOf(parent); if (!w) return;
    XEvent e; std::memset(&e, 0, sizeof e);
    e.type = down ? ButtonPress : ButtonRelease;
    e.xbutton.display = g_dpy; e.xbutton.window = w; e.xbutton.x = x; e.xbutton.y = y; e.xbutton.button = unsigned(button);
    e.xbutton.state = down ? 0 : (button == 1 ? Button1Mask : Button3Mask);
    static Time t = 1000; t += 600; e.xbutton.time = t;
    send(w, e, down ? ButtonPressMask : ButtonReleaseMask);
}
bool mouseWheel(void* parent, int x, int y, int notches) {
    g_what = "mouseWheel";
    Window w = childOf(parent); if (!w) return false;
    for (int i = 0; i < std::abs(notches); ++i)
        for (int d = 0; d < 2; ++d) {
            XEvent e; std::memset(&e, 0, sizeof e);
            e.type = d == 0 ? ButtonPress : ButtonRelease;
            e.xbutton.display = g_dpy; e.xbutton.window = w; e.xbutton.x = x; e.xbutton.y = y; e.xbutton.button = notches > 0 ? 4u : 5u;
            send(w, e, d == 0 ? ButtonPressMask : ButtonReleaseMask);
        }
    return true;
}

bool capture(void* parent, std::vector<std::uint32_t>& rgb, int& w, int& h) {
    if (!g_map) return false;
    Window win = childOf(parent); if (!win) return false;
    XWindowAttributes a;
    if (!XGetWindowAttributes(g_dpy, win, &a) || a.map_state != IsViewable) return false;
    XImage* im = XGetImage(g_dpy, win, 0, 0, unsigned(a.width), unsigned(a.height), AllPlanes, ZPixmap);
    if (!im) return false;
    w = a.width; h = a.height; rgb.assign(std::size_t(w) * h, 0);
    for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) rgb[std::size_t(y) * w + x] = std::uint32_t(XGetPixel(im, x, y)) & 0xFFFFFF;
    XDestroyImage(im);
    return true;
}
unsigned guiObjects() { return 0; }
std::size_t heapBytes() { struct mallinfo2 mi = mallinfo2(); return mi.uordblks + mi.hblkhd; }
std::size_t heapSlack(int cycles) { return std::size_t(cycles) * 1500; }
bool memoryIsAuthoritative() { return true; }
std::string describe() { return std::string("X11 ") + (g_dpy ? DisplayString(g_dpy) : "?") + (g_map ? " (parent mapped)" : " (parent never mapped)"); }

} // namespace hostp
#endif

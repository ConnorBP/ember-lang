#if defined(__APPLE__)
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <mach/mach.h>

#include "host_platform.hpp"

#include <chrono>
#include <map>

namespace hostp {

namespace {
bool g_map = false;
std::map<void*, NSWindow*> g_windows;
NSView* childOf(void* parent) { NSArray* a = [(NSView*)parent subviews]; return [a count] ? [a lastObject] : nil; }
}

bool init(bool mapWindows) {
    g_map = mapWindows;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
    }
    return NSApp != nil;
}
void shutdown() {}

void* createParent(int w, int h) {
    @autoreleasepool {
        NSWindow* win = [[NSWindow alloc] initWithContentRect:NSMakeRect(40, 40, w, h) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO];
        [win setReleasedWhenClosed:NO];
        NSView* v = [win contentView];
        if (g_map) [win orderFrontRegardless];
        g_windows[(void*)v] = win;
        return (void*)v;
    }
}
void destroyParent(void* p) {
    auto it = g_windows.find(p);
    if (it == g_windows.end()) return;
    NSWindow* win = it->second;
    @autoreleasepool { [win orderOut:nil]; [win setContentView:nil]; [win close]; }
    [win release];
    [CATransaction flush];
    g_windows.erase(it);
}
void resizeParent(void* p, int w, int h) {
    auto it = g_windows.find(p);
    if (it != g_windows.end()) [it->second setContentSize:NSMakeSize(w, h)];
}

void pump(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    do {
        @autoreleasepool {
            [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.004]];
            for (;;) {
                NSEvent* e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:nil inMode:NSDefaultRunLoopMode dequeue:YES];
                if (!e) break;
                [NSApp sendEvent:e];
            }
        }
    } while (std::chrono::steady_clock::now() < end);
}

Steinberg::FUnknown* runLoop() { return nullptr; }

int childCount(void* parent) { return int([[(NSView*)parent subviews] count]); }

static NSEvent* makeEvent(void* parent, NSEventType type, int x, int y, int clicks) {
    NSView* pv = (NSView*)parent;
    NSWindow* win = [pv window];
    const double h = [pv bounds].size.height;
    return [NSEvent mouseEventWithType:type location:NSMakePoint(x, h - y) modifierFlags:0 timestamp:[[NSProcessInfo processInfo] systemUptime]
                          windowNumber:[win windowNumber] context:nil eventNumber:0 clickCount:clicks pressure:1.0];
}

void mouseMove(void* parent, int x, int y) {
    NSView* c = childOf(parent); if (!c) return;
    [c mouseMoved:makeEvent(parent, NSEventTypeMouseMoved, x, y, 0)];
}
void mouseButton(void* parent, int x, int y, int button, bool down, int clickCount) {
    NSView* c = childOf(parent); if (!c) return;
    if (button == 1) {
        NSEvent* e = makeEvent(parent, down ? NSEventTypeLeftMouseDown : NSEventTypeLeftMouseUp, x, y, clickCount);
        if (down) [c mouseDown:e]; else [c mouseUp:e];
    } else {
        NSEvent* e = makeEvent(parent, down ? NSEventTypeRightMouseDown : NSEventTypeRightMouseUp, x, y, clickCount);
        if (down) [c rightMouseDown:e]; else [c rightMouseUp:e];
    }
}
bool mouseWheel(void*, int, int, int) { return false; }   // a synthetic scroll event cannot carry a window position without the window server

bool capture(void* parent, std::vector<std::uint32_t>& rgb, int& w, int& h) {
    NSView* c = childOf(parent); if (!c) return false;
    @autoreleasepool {
        NSRect b = [c bounds];
        NSBitmapImageRep* rep = [c bitmapImageRepForCachingDisplayInRect:b];
        if (!rep) return false;
        [c cacheDisplayInRect:b toBitmapImageRep:rep];      // runs the plugin's own drawRect:
        w = int([rep pixelsWide]); h = int([rep pixelsHigh]);
        rgb.assign(std::size_t(w) * std::size_t(h), 0);
        for (int y = 0; y < h; ++y) for (int x = 0; x < w; ++x) {
            NSColor* col = [[rep colorAtX:x y:y] colorUsingColorSpace:[NSColorSpace sRGBColorSpace]];
            if (!col) continue;
            rgb[std::size_t(y) * w + x] = (std::uint32_t(lround([col redComponent] * 255)) << 16) | (std::uint32_t(lround([col greenComponent] * 255)) << 8) | std::uint32_t(lround([col blueComponent] * 255));
        }
    }
    return true;
}

unsigned guiObjects() { return 0; }
std::size_t heapBytes() {
    task_vm_info_data_t info; mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, (task_info_t)&info, &n) != KERN_SUCCESS) return 0;
    return std::size_t(info.phys_footprint);
}
std::size_t heapSlack(int) { return 8u << 20; }
int xErrorCount() { return 0; }
int droppedEvents() { return 0; }
bool memoryIsAuthoritative() { return false; }
std::string describe() { return std::string("Cocoa (parent window ") + (g_map ? "shown" : "never shown") + ")"; }

} // namespace hostp
#endif

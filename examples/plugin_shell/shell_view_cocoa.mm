// shell_view_cocoa.mm - the macOS window: an NSView added to the host's NSView, drawn with CoreGraphics (interpolation
// off, so pixels stay sharp), with an NSTimer tick. The view class is made at run time under a name that cannot
// clash: two copies of the plugin in one host would otherwise register the same class twice.
#if defined(__APPLE__)
#import <Cocoa/Cocoa.h>
#import <objc/runtime.h>
#import <objc/message.h>

#include "shell_view.hpp"

#include <cstdio>

namespace shell {

namespace {

class CocoaBackend;
Class g_viewClass = nil;
int g_viewClassRefs = 0;

CocoaBackend* backendOf(id self);

class CocoaBackend final : public Backend {
public:
    ~CocoaBackend() override { detach(); }

    bool attach(void* parent, ShellView& view, int w, int h) override {
        view_ = &view;
        NSView* parentView = (NSView*)parent;
        if (!parentView) return false;
        if (!g_viewClass) {
            char name[96];
            std::snprintf(name, sizeof name, "CinderboxView_%p", (void*)&g_viewClass);
            Class c = objc_allocateClassPair([NSView class], name, 0);
            if (!c) return false;
            class_addIvar(c, "cbx", sizeof(void*), sizeof(void*) == 8 ? 3 : 2, "^v");
            class_addMethod(c, @selector(drawRect:), (IMP)drawRect, "v@:{CGRect={CGPoint=dd}{CGSize=dd}}");
            class_addMethod(c, @selector(isFlipped), (IMP)isFlipped, "c@:");
            class_addMethod(c, @selector(acceptsFirstMouse:), (IMP)acceptsFirstMouse, "c@:@");
            class_addMethod(c, @selector(mouseDown:), (IMP)mouseDown, "v@:@");
            class_addMethod(c, @selector(mouseUp:), (IMP)mouseUp, "v@:@");
            class_addMethod(c, @selector(mouseDragged:), (IMP)mouseMoved, "v@:@");
            class_addMethod(c, @selector(mouseMoved:), (IMP)mouseMoved, "v@:@");
            class_addMethod(c, @selector(rightMouseDown:), (IMP)rightDown, "v@:@");
            class_addMethod(c, @selector(rightMouseUp:), (IMP)rightUp, "v@:@");
            class_addMethod(c, @selector(rightMouseDragged:), (IMP)mouseMoved, "v@:@");
            class_addMethod(c, @selector(mouseExited:), (IMP)mouseExited, "v@:@");
            class_addMethod(c, @selector(scrollWheel:), (IMP)scrollWheel, "v@:@");
            class_addMethod(c, @selector(updateTrackingAreas), (IMP)updateTrackingAreas, "v@:");
            objc_registerClassPair(c);
            g_viewClass = c;
        }
        ++g_viewClassRefs;
        nsview_ = [[g_viewClass alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
        if (!nsview_) return false;
        Ivar iv = class_getInstanceVariable(g_viewClass, "cbx");
        *(void**)((char*)nsview_ + ivar_getOffset(iv)) = this;
        [parentView addSubview:nsview_];
        [nsview_ updateTrackingAreas];
        CocoaBackend* self = this;
        timer_ = [[NSTimer timerWithTimeInterval:1.0 / 60.0 repeats:YES block:^(NSTimer*) { if (self->view_) self->view_->tick(); }] retain];
        [[NSRunLoop currentRunLoop] addTimer:timer_ forMode:NSRunLoopCommonModes];
        return true;
    }

    void detach() override {
        if (timer_) { [timer_ invalidate]; [timer_ release]; timer_ = nil; }
        if (nsview_) {
            Ivar iv = class_getInstanceVariable(g_viewClass, "cbx");
            *(void**)((char*)nsview_ + ivar_getOffset(iv)) = nullptr;
            // a tracking area holds its owner (the view) strongly: take them off or the view is never freed
            for (NSTrackingArea* a in [NSArray arrayWithArray:[nsview_ trackingAreas]]) [nsview_ removeTrackingArea:a];
            [nsview_ removeFromSuperview];
            [nsview_ release];
            nsview_ = nil;
            --g_viewClassRefs;
        }
        view_ = nullptr;
    }

    void resize(int w, int h) override { if (nsview_) [nsview_ setFrameSize:NSMakeSize(w, h)]; }

    void present(const std::uint32_t* px, int w, int h) override {
        last_ = px; lw_ = w; lh_ = h;
        if (nsview_) [nsview_ setNeedsDisplay:YES];
    }

    double backingScale() const override {
        if (nsview_ && [nsview_ window]) return [[nsview_ window] backingScaleFactor];
        return 1.0;
    }

    ShellView* view() const { return view_; }

    void draw(NSRect) {
        if (!last_ || !nsview_) return;
        CGContextRef ctx = [[NSGraphicsContext currentContext] CGContext];
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
        CGDataProviderRef dp = CGDataProviderCreateWithData(nullptr, last_, std::size_t(lw_) * std::size_t(lh_) * 4, nullptr);
        CGImageRef img = CGImageCreate(std::size_t(lw_), std::size_t(lh_), 8, 32, std::size_t(lw_) * 4, cs,
                                       kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little, dp, nullptr, false, kCGRenderingIntentDefault);
        if (img) {
            NSRect b = [nsview_ bounds];
            CGContextSaveGState(ctx);
            CGContextSetInterpolationQuality(ctx, kCGInterpolationNone);
            CGContextTranslateCTM(ctx, 0, b.size.height);       // the view is flipped, images are not
            CGContextScaleCTM(ctx, 1, -1);
            CGContextDrawImage(ctx, CGRectMake(0, 0, b.size.width, b.size.height), img);
            CGContextRestoreGState(ctx);
            CGImageRelease(img);
        }
        CGDataProviderRelease(dp);
        CGColorSpaceRelease(cs);
    }

    static int mods(NSEvent* e) {
        const NSEventModifierFlags f = [e modifierFlags];
        int m = 0;
        if (f & NSEventModifierFlagShift) m |= Screen::kShift;
        if (f & (NSEventModifierFlagCommand | NSEventModifierFlagControl)) m |= Screen::kCtrl;
        if (f & NSEventModifierFlagOption) m |= Screen::kAlt;
        return m;
    }
    static void where(id self, NSEvent* e, int* x, int* y) {
        const NSPoint p = [(NSView*)self convertPoint:[e locationInWindow] fromView:nil];
        *x = int(p.x); *y = int(p.y);
    }
    static void drawRect(id self, SEL, NSRect r) { if (auto* b = backendOf(self)) b->draw(r); }
    static BOOL isFlipped(id, SEL) { return YES; }
    static BOOL acceptsFirstMouse(id, SEL, NSEvent*) { return YES; }
    static void mouseDown(id self, SEL, NSEvent* e) {
        if (auto* b = backendOf(self); b && b->view()) { int x, y; where(self, e, &x, &y); b->view()->mouseDown(x, y, Screen::kLeft, mods(e), [e clickCount] >= 2); }
    }
    static void mouseUp(id self, SEL, NSEvent* e) {
        if (auto* b = backendOf(self); b && b->view()) { int x, y; where(self, e, &x, &y); b->view()->mouseUp(x, y, Screen::kLeft, mods(e)); }
    }
    static void rightDown(id self, SEL, NSEvent* e) {
        if (auto* b = backendOf(self); b && b->view()) { int x, y; where(self, e, &x, &y); b->view()->mouseDown(x, y, Screen::kRight, mods(e), false); }
    }
    static void rightUp(id self, SEL, NSEvent* e) {
        if (auto* b = backendOf(self); b && b->view()) { int x, y; where(self, e, &x, &y); b->view()->mouseUp(x, y, Screen::kRight, mods(e)); }
    }
    static void mouseMoved(id self, SEL, NSEvent* e) {
        if (auto* b = backendOf(self); b && b->view()) {
            int x, y; where(self, e, &x, &y);
            const NSUInteger pressed = [NSEvent pressedMouseButtons];
            b->view()->mouseMove(x, y, int(pressed & 1 ? Screen::kLeft : 0) | int(pressed & 2 ? Screen::kRight : 0), mods(e));
        }
    }
    static void mouseExited(id self, SEL, NSEvent*) { if (auto* b = backendOf(self); b && b->view()) b->view()->pointerLeft(); }
    static void scrollWheel(id self, SEL, NSEvent* e) {
        if (auto* b = backendOf(self); b && b->view()) {
            int x, y; where(self, e, &x, &y);
            const double dy = [e scrollingDeltaY];
            b->view()->wheelAt(x, y, float([e hasPreciseScrollingDeltas] ? dy / 10.0 : dy), mods(e));
        }
    }
    static void updateTrackingAreas(id self, SEL) {
        struct objc_super sup = {self, [NSView class]};
        ((void (*)(struct objc_super*, SEL))objc_msgSendSuper)(&sup, @selector(updateTrackingAreas));
        for (NSTrackingArea* a in [(NSView*)self trackingAreas]) [(NSView*)self removeTrackingArea:a];
        NSTrackingArea* t = [[NSTrackingArea alloc] initWithRect:NSZeroRect
            options:NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways | NSTrackingInVisibleRect
            owner:self userInfo:nil];
        [(NSView*)self addTrackingArea:t];
        [t release];
    }

private:
    NSView* nsview_ {nil};
    NSTimer* timer_ {nil};
    ShellView* view_ {nullptr};
    const std::uint32_t* last_ {nullptr};
    int lw_ {0}, lh_ {0};
};

CocoaBackend* backendOf(id self) {
    Ivar iv = class_getInstanceVariable(g_viewClass, "cbx");
    return *(CocoaBackend**)((char*)self + ivar_getOffset(iv));
}

} // namespace

std::unique_ptr<Backend> makeBackend() { return std::make_unique<CocoaBackend>(); }
const char* platformTypeName() { return kPlatformType::NSView; }

} // namespace shell
#endif

#include "shell_view.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace shell {

namespace {
std::atomic<int> g_liveViews {0}, g_liveBackends {0};
}

ShellView::ShellView(std::unique_ptr<Screen> screen) : screen_(std::move(screen)), t0_(std::chrono::steady_clock::now()) { ++g_liveViews; }

ShellView::~ShellView() {
    if (attached_) removed();
    screen_.reset();                       // the screen uses what is held, so it goes first
    if (held_) held_->release();
    --g_liveViews;
}

int32 ShellView::liveViews() { return g_liveViews.load(); }
int32 ShellView::liveBackends() { return g_liveBackends.load(); }

tresult ShellView::queryInterface(const TUID iid, void** obj) {
    if (!obj) return kInvalidArgument;
    *obj = nullptr;
    if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, IPlugView::iid.data)) *obj = static_cast<IPlugView*>(this);
    else if (iidEqual(iid, IPlugViewContentScaleSupport::iid.data)) *obj = static_cast<IPlugViewContentScaleSupport*>(this);
    else if (iidEqual(iid, IShellViewTest::iid.data)) *obj = static_cast<IShellViewTest*>(this);
    else return kNoInterface;
    addRef();
    return kResultOk;
}

tresult ShellView::isPlatformTypeSupported(FIDString type) {
    return (type && std::strcmp(type, platformTypeName()) == 0) ? kResultTrue : kResultFalse;
}

tresult ShellView::attached(void* parent, FIDString type) {
    if (!parent || isPlatformTypeSupported(type) != kResultTrue) return kInvalidArgument;
    if (attached_) removed();                       // a view attached twice: start clean
    backend_ = makeBackend();
    if (!backend_) return kNotImplemented;
    backend_->setFrame(frame_);
    if (!backend_->attach(parent, *this, kCanvasW * pixel_, kCanvasH * pixel_)) { backend_.reset(); return kResultFalse; }
    ++g_liveBackends;
    renderScale_ = std::max(1, int(std::lround(pixel_ * backend_->backingScale())));
    attached_ = true;
    dirty_ = true;
    t0_ = std::chrono::steady_clock::now();
    render();
    return kResultOk;
}

tresult ShellView::removed() {
    if (screen_) screen_->closing();                // ends any edit a drag left open
    if (backend_) { backend_->detach(); backend_.reset(); --g_liveBackends; }
    attached_ = false;
    pointerInside_ = false;
    return kResultOk;
}

tresult ShellView::onWheel(float distance) {
    if (!attached_ || !pointerInside_) return kResultFalse;
    screen_->wheel(canvasX(lastX_), canvasX(lastY_), distance, 0);
    dirty_ = true;
    return kResultTrue;
}

static int vkToInternal(int16 modifiers) {
    int m = 0;
    if (modifiers & KeyModifier::kShift) m |= Screen::kShift;
    if (modifiers & (KeyModifier::kCommand | KeyModifier::kControl)) m |= Screen::kCtrl;
    if (modifiers & KeyModifier::kAlternate) m |= Screen::kAlt;
    return m;
}

tresult ShellView::onKeyDown(char16 key, int16 keyCode, int16 modifiers) {
    // keys are ours only while the pointer is over the window; the rest, above all the space bar, go to the host
    if (!attached_ || !pointerInside_) return kResultFalse;
    const bool used = screen_->key(keyCode, key, vkToInternal(modifiers), true);
    if (used) dirty_ = true;
    return used ? kResultTrue : kResultFalse;
}

tresult ShellView::onKeyUp(char16 key, int16 keyCode, int16 modifiers) {
    if (!attached_ || !pointerInside_) return kResultFalse;
    const bool used = screen_->key(keyCode, key, vkToInternal(modifiers), false);
    return used ? kResultTrue : kResultFalse;
}

tresult ShellView::getSize(ViewRect* size) {
    if (!size) return kInvalidArgument;
    size->left = 0; size->top = 0; size->right = kCanvasW * pixel_; size->bottom = kCanvasH * pixel_;
    return kResultOk;
}

tresult ShellView::checkSizeConstraint(ViewRect* r) {
    if (!r) return kInvalidArgument;
    int px = int(std::lround(double(r->getWidth()) / kCanvasW));
    px = std::min(4, std::max(2, px));
    r->right = r->left + kCanvasW * px; r->bottom = r->top + kCanvasH * px;
    return kResultOk;
}

tresult ShellView::onSize(ViewRect* r) {
    if (!r) return kInvalidArgument;
    ViewRect c = *r;
    checkSizeConstraint(&c);
    applyPixelSize(c.getWidth() / kCanvasW, false);
    return kResultOk;
}

tresult ShellView::onFocus(TBool state) {
    if (!state) pointerLeft();
    return kResultOk;
}

tresult ShellView::setFrame(IPlugFrame* frame) {
    frame_ = frame;                                 // not owned: the host owns the frame for the view's life
    if (backend_) backend_->setFrame(frame);
    return kResultOk;
}

tresult ShellView::canResize() { return kResultTrue; }

tresult ShellView::setContentScaleFactor(float f) {
    // whole steps only: 100% = 2, 150% = 3, 200% = 4 (125% stays at 2 and stays sharp)
    const int px = std::min(4, std::max(2, int(std::floor(2.0 * double(f) + 0.25))));
    applyPixelSize(px, true);
    return kResultOk;
}

void ShellView::applyPixelSize(int px, bool askHost) {
    if (px == pixel_ || inResize_) return;
    inResize_ = true;
    pixel_ = px;
    if (backend_) {
        backend_->resize(kCanvasW * pixel_, kCanvasH * pixel_);
        renderScale_ = std::max(1, int(std::lround(pixel_ * backend_->backingScale())));
    }
    dirty_ = true;
    if (askHost && frame_ && attached_) {
        ViewRect r {0, 0, kCanvasW * pixel_, kCanvasH * pixel_};
        frame_->resizeView(this, &r);
    }
    inResize_ = false;
}

void ShellView::render() {
    if (!attached_ || !backend_) return;
    const double t = fixedT_ >= 0 ? fixedT_ : std::chrono::duration<double>(std::chrono::steady_clock::now() - t0_).count();
    screen_->draw(canvas_, t);
    const std::size_t need = std::size_t(kCanvasW) * kCanvasH * renderScale_ * renderScale_;
    if (frame32_.size() != need) frame32_.assign(need, 0);
    canvas_.expand(frame32_.data(), renderScale_);
    backend_->present(frame32_.data(), kCanvasW * renderScale_, kCanvasH * renderScale_);
    ++frames_;
    dirty_ = false;
}

void ShellView::tick() {
    if (!attached_) return;
    screen_->clock(fixedT_ >= 0 ? fixedT_ : std::chrono::duration<double>(std::chrono::steady_clock::now() - t0_).count());
    if (dirty_ || screen_->animating()) render();
}

tresult ShellView::renderNow() { render(); return kResultOk; }

tresult ShellView::snapshot(std::uint32_t* rgb, int32 cap, int32* w, int32* h) {
    const int W = kCanvasW * renderScale_, H = kCanvasH * renderScale_;
    if (w) *w = W;
    if (h) *h = H;
    if (frame32_.empty() || !rgb || cap < W * H) return kResultFalse;
    std::memcpy(rgb, frame32_.data(), std::size_t(W) * H * 4);
    return kResultOk;
}

void ShellView::mouseMove(int x, int y, int buttons, int mods) {
    if (!attached_) return;
    lastX_ = x; lastY_ = y; pointerInside_ = true;
    screen_->mouseMove(canvasX(x), canvasX(y), buttons, mods);
    dirty_ = true;
}
void ShellView::mouseDown(int x, int y, int button, int mods, bool dbl) {
    if (!attached_) return;
    lastX_ = x; lastY_ = y; pointerInside_ = true;
    screen_->mouseDown(canvasX(x), canvasX(y), button, mods, dbl);
    dirty_ = true;
}
void ShellView::mouseUp(int x, int y, int button, int mods) {
    if (!attached_) return;
    lastX_ = x; lastY_ = y;
    screen_->mouseUp(canvasX(x), canvasX(y), button, mods);
    dirty_ = true;
}
void ShellView::wheelAt(int x, int y, float notches, int mods) {
    if (!attached_) return;
    lastX_ = x; lastY_ = y; pointerInside_ = true;
    screen_->wheel(canvasX(x), canvasX(y), notches, mods);
    dirty_ = true;
}
void ShellView::pointerLeft() {
    if (!pointerInside_) return;
    pointerInside_ = false;
    if (screen_) screen_->pointerLeft();
    dirty_ = true;
}

} // namespace shell

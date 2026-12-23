// music_host_view.inc - the editor window of Hearthbox as a music program uses it: created through the factory, attached to a window
// of the host's, clicked through the operating system, closed and opened again. Included by music_host.cpp.
#include "host_platform.hpp"
#include "shell_view_test.hpp"

class ViewFrame final : public IPlugFrame {
public:
    IPlugView* view {nullptr};
    void* parent {nullptr};
    int resizes {0};
    tresult PLUGIN_API queryInterface(const TUID iid, void** obj) override {
        if (iidEqual(iid, FUnknown::iid.data) || iidEqual(iid, IPlugFrame::iid.data)) { *obj = static_cast<IPlugFrame*>(this); return kResultOk; }
        if (iidEqual(iid, Linux::IRunLoop::iid.data)) if (FUnknown* r = hostp::runLoop()) return r->queryInterface(iid, obj);
        *obj = nullptr; return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 2; }
    uint32 PLUGIN_API release() override { return 1; }
    tresult PLUGIN_API resizeView(IPlugView* v, ViewRect* r) override { ++resizes; if (parent) hostp::resizeParent(parent, r->getWidth(), r->getHeight()); return v->onSize(r); }
};

static bool viewSnapshot(IPlugView* v, std::vector<std::uint32_t>& px, int& w, int& h) {
    shell::IShellViewTest* t = nullptr;
    if (v->queryInterface(shell::IShellViewTest::iid.data, reinterpret_cast<void**>(&t)) != kResultOk || !t) return false;
    px.assign(2000 * 2000, 0);
    int32 ww = 0, hh = 0;
    const bool ok = t->snapshot(px.data(), int32(px.size()), &ww, &hh) == kResultOk;
    t->release();
    if (ok) { w = ww; h = hh; px.resize(std::size_t(w) * std::size_t(h)); }
    return ok;
}
static int viewFrames(IPlugView* v) {
    shell::IShellViewTest* t = nullptr;
    if (v->queryInterface(shell::IShellViewTest::iid.data, reinterpret_cast<void**>(&t)) != kResultOk || !t) return -1;
    const int n = t->frames();
    t->release();
    return n;
}
static int viewLive(IPlugView* v) {
    shell::IShellViewTest* t = nullptr;
    if (v->queryInterface(shell::IShellViewTest::iid.data, reinterpret_cast<void**>(&t)) != kResultOk || !t) return -1;
    const int n = t->liveViews();
    t->release();
    return n;
}
static std::string viewText(Session& s) {
    std::vector<char> buf(8192);
    const int n = s.ctl->getText(buf.data(), int32(buf.size()));
    return std::string(buf.data(), std::size_t(std::max(0, std::min<int>(n, int(buf.size())))));
}
static Recipe viewRecipe(Session& s) { int32 f[kRecipeInts] {}; s.ctl->getRecipe(f); int v[kRecipeInts]; for (int i = 0; i < kRecipeInts; ++i) v[i] = f[i]; Recipe r; recipeFromInts(v, r); return r; }

static void testView(Ctx& c) {
    if (g_noView) { skip("view: the editor window", "--no-view"); return; }
    if (!hostp::init(g_map)) { skip("view: the editor window", "no display or GUI session here"); return; }
    std::printf("  view tests on %s\n", hostp::describe().c_str());
    auto s = open(c.factory, c.cls.cid, 48000, 512, false, kRealtime, false, true);
    if (!s) { hostp::shutdown(); return; }
    s->ctrl->setComponentHandler(&s->handler);
    check(s->ctrl->createView("somethingelse") == nullptr, "view: an unknown view type returns null");
    IPlugView* v = s->ctrl->createView("editor");
    if (!check(v != nullptr, "view: createView(\"editor\") returns a view")) { hostp::shutdown(); return; }
    const char* type = kPlatformType::X11EmbedWindowID;
#if defined(_WIN32)
    type = kPlatformType::HWND;
#elif defined(__APPLE__)
    type = kPlatformType::NSView;
#endif
    check(v->isPlatformTypeSupported(type) == kResultTrue, std::string("view: the platform type ") + type + " is supported");
    check(v->isPlatformTypeSupported("NoSuchType") != kResultTrue, "view: an unknown platform type is refused");
    ViewRect r {}; v->getSize(&r);
    check(r.getWidth() == 640 && r.getHeight() == 576, "view: size 640 x 576 (a canvas pixel is two)", std::to_string(r.getWidth()) + "x" + std::to_string(r.getHeight()));
    ViewFrame frame; frame.view = v;
    v->setFrame(&frame);
    void* parent = hostp::createParent(r.getWidth(), r.getHeight());
    frame.parent = parent;
    check(v->attached(parent, type) == kResultOk, "view: attached to the host's window");
    hostp::pump(200);
    check(hostp::childCount(parent) == 1, "view: one child window inside the parent", std::to_string(hostp::childCount(parent)));
    check(viewLive(v) >= 1, "view: the plugin counts a live view", std::to_string(viewLive(v)));
    std::vector<std::uint32_t> px; int w = 0, h = 0;
    const bool got = viewSnapshot(v, px, w, h);
    check(got && w == 640 && h == 576, "view: a picture of the first frame can be read", std::to_string(w) + "x" + std::to_string(h));
    if (got) {
        std::set<std::uint32_t> colours(px.begin(), px.end());
        check(colours.size() >= 5, "view: the picture is not blank", std::to_string(colours.size()) + " colours");
        // control: an empty buffer would have one colour
        check(colours.size() != 1, "view: control, a blank picture would have a single colour");
    }
    check(viewFrames(v) >= 1, "view: a frame has been drawn", std::to_string(viewFrames(v)));
    auto clickAt = [&](int cx, int cy) {
        const int wx = cx * 2 + 1, wy = cy * 2 + 1;
        hostp::mouseMove(parent, wx, wy); hostp::pump(60);
        hostp::mouseButton(parent, wx, wy, 1, true, 1); hostp::pump(30);
        hostp::mouseButton(parent, wx, wy, 1, false, 1); hostp::pump(80);
    };
    // the MAKE page's UPBEAT tile (canvas 160..232 x 48..86): a click through the system makes an upbeat tune
    const std::string t0 = viewText(*s);
    const int dirty0 = s->handler.dirty.load();
    clickAt(196, 67);
    const Recipe rc = viewRecipe(*s);
    check(rc.mood == 2 && viewText(*s) != t0, "view: a click on the UPBEAT tile makes an upbeat tune", std::to_string(rc.mood));
    check(s->handler.dirty.load() > dirty0, "view: and the host is told the project changed (setDirty)");
    {   // control: a click on nothing leaves the tune alone
        const std::string t1 = viewText(*s);
        clickAt(300, 130);
        check(viewText(*s) == t1, "view: control, a click beside the controls leaves the tune alone");
    }
    // NEW SEED (canvas 244..312 x 108..124): another tune, still upbeat
    const std::string t2 = viewText(*s);
    clickAt(278, 116);
    check(viewText(*s) != t2 && viewRecipe(*s).mood == 2, "view: NEW SEED makes another tune in the same mood");
    // the PATTERN tab and a click on a grid cell: an edit of the text
    clickAt(6 + 2 * 61 + 28, 280);
    const std::string t3 = viewText(*s);
    clickAt(46 + 3 * 8 + 3, 48 + (14 - 3) * 6 + 3);
    check(viewText(*s) != t3, "view: on PATTERN a click on the grid changes the tune text");
    // the TUNE tab: click into the lead row, type a degree; the pointer is still over the window
    clickAt(6 + 3 * 61 + 28, 280);
    clickAt(24 + 12 * 6 + 2, 47 + 9 + 2);
    const std::string t4 = viewText(*s);
    const tresult k1 = v->onKeyDown(u'9', 0, 0);
    const tresult k2 = v->onKeyDown(u'8', 0, 0);
    check(k1 == kResultTrue && k2 == kResultTrue && viewText(*s) != t4, "view: typing in the TUNE text changes the tune");
    check(v->onKeyDown(u'z', 0, 0) == kResultTrue && viewText(*s) != t4 + "x", "view: a letter no row accepts is used (and refused) without a crash");
    v->onKeyDown(0, VirtualKey::KEY_ESCAPE, 0);
    check(v->onKeyDown(u' ', VirtualKey::KEY_SPACE, 0) != kResultTrue, "view: the space bar goes back to the host when the text is not being edited");
    hostp::mouseMove(parent, 640 - 4, 576 - 4); hostp::pump(40);
    // close in the middle of a drag: the edit is ended
    clickAt(6 + 1 * 61 + 28, 280);
    hostp::mouseMove(parent, 150, 60); hostp::pump(30);
    hostp::mouseButton(parent, 150, 60, 1, true, 1); hostp::pump(30);
    hostp::mouseMove(parent, 200, 62); hostp::pump(30);
    check(v->removed() == kResultOk, "view: removed() in the middle of a drag");
    hostp::mouseButton(parent, 200, 62, 1, false, 1); hostp::pump(40);
    check(s->handler.unbracketed == 0, "view: every edit the window made was a begin, perform, end", std::to_string(s->handler.unbracketed));
    {
        int open = 0; { std::lock_guard<std::mutex> g(s->handler.m); for (auto& kv : s->handler.open) open += kv.second; }
        check(open == 0, "view: no edit is left open when the window closes", std::to_string(open));
    }
    check(hostp::childCount(parent) == 0, "view: the child window is gone after removed()", std::to_string(hostp::childCount(parent)));
    check(v->attached(parent, type) == kResultOk, "view: attached again, the window reopened");
    hostp::pump(100);
    check(viewRecipe(*s).mood == 2, "view: the tune is the same after reopening");
    check(v->removed() == kResultOk, "view: removed again");
    v->setFrame(nullptr);
    v->release();
    hostp::destroyParent(parent);
    // opened and closed many times, nothing stays
    for (int i = 0; i < 20; ++i) {
        IPlugView* w2 = s->ctrl->createView("editor");
        void* par = hostp::createParent(640, 576);
        ViewFrame f2; f2.view = w2; f2.parent = par; w2->setFrame(&f2);
        w2->attached(par, type); hostp::pump(8);
        w2->removed(); w2->setFrame(nullptr); w2->release(); hostp::destroyParent(par);
    }
    IPlugView* last = s->ctrl->createView("editor");
    const int live = viewLive(last);
    last->release();
    check(live == 1, "view: twenty windows opened and closed leave no view behind", std::to_string(live));
    hostp::shutdown();
}

// host_ui.inc - included by plugin_host.cpp: a rig that opens the plugin's editor in the test host and drives it with
// real events (mouse through the window system, keys through IPlugView), takes pictures at any pixel size, and the
// tests and the picture tour built on it. Nothing here knows the plugin's layout except the canvas coordinates the
// tour clicks; the layout may change and the tour is edited with it.
struct Rig {
    Plugin p;
    HostHandler hh;
    HostFrame frame;
    IPlugView* v {nullptr};
    shell::IShellViewTest* t {nullptr};
    IPlugViewContentScaleSupport* cs {nullptr};
    void* parent {nullptr};
    int px {2};
    bool opened {false};

    bool create(Ctx& c, double rate = 48000, int block = 512) {
        std::string err;
        if (!p.create(c.factory, c.cls.cid, err)) return false;
        if (!p.setup(2, rate, block)) return false;
        p.ctrl->setComponentHandler(&hh);
        return true;
    }
    // attach a new editor view; scale 1.0 = pixel 2, 1.5 = 3, 2.0 = 4
    bool open(float scale = 1.0f, double fixedTime = -1.0) {
        v = p.ctrl->createView("editor");
        if (!v) return false;
        v->queryInterface(shell::IShellViewTest::iid.data, reinterpret_cast<void**>(&t));
        v->queryInterface(IPlugViewContentScaleSupport::iid.data, reinterpret_cast<void**>(&cs));
        frame.view = v;
        v->setFrame(&frame);
        if (cs && scale != 1.0f) cs->setContentScaleFactor(scale);
        ViewRect r {}; v->getSize(&r);
        parent = hostp::createParent(r.getWidth(), r.getHeight());
        frame.parent = parent;
        if (t && fixedTime >= 0) t->setFixedTime(fixedTime);
        if (v->attached(parent, platformType()) != kResultOk) return false;
        px = t ? t->pixelSize() : 2;
        opened = true;
        hostp::pump(60);
        return true;
    }
    void close() {
        if (!v) return;
        v->removed();
        if (t) t->release();
        if (cs) cs->release();
        v->release();
        hostp::destroyParent(parent);
        v = nullptr; t = nullptr; cs = nullptr; parent = nullptr; opened = false;
    }
    void destroy() { close(); p.ctrl->setComponentHandler(nullptr); p.destroy(); }

    int wx(int cx) const { return cx * px + px / 2; }
    void move(int cx, int cy) { hostp::mouseMove(parent, wx(cx), wx(cy)); hostp::pump(30); }
    void down(int cx, int cy, int button = 1, int clicks = 1) { hostp::mouseButton(parent, wx(cx), wx(cy), button, true, clicks); hostp::pump(20); }
    void up(int cx, int cy, int button = 1, int clicks = 1) { hostp::mouseButton(parent, wx(cx), wx(cy), button, false, clicks); hostp::pump(30); }
    void click(int cx, int cy) { move(cx, cy); down(cx, cy); up(cx, cy); }
    void dblclick(int cx, int cy) { move(cx, cy); down(cx, cy); up(cx, cy); down(cx, cy, 1, 2); up(cx, cy, 1, 2); }
    void drag(int cx, int cy, int dy, int steps = 10) {
        move(cx, cy); down(cx, cy);
        for (int s = 1; s <= steps; ++s) { hostp::mouseMove(parent, wx(cx), wx(cy + dy * s / steps)); hostp::pump(12); }
        up(cx, cy + dy);
    }
    void wheel(int cx, int cy, int notches) { move(cx, cy); hostp::mouseWheel(parent, wx(cx), wx(cy), notches); hostp::pump(40); }
    tresult key(int vk, int mods = 0) { return v->onKeyDown(0, int16(vk), int16(mods)); }
    void at(double seconds) { if (t) t->setFixedTime(seconds); if (t) t->renderNow(); }
    void render() { if (t) t->renderNow(); }
    int frames() { return t ? t->frames() : 0; }
    bool shot(const std::string& name, const std::string& dir) {
        render();
        std::vector<std::uint32_t> pxs(2000 * 2000); int32 w = 0, h = 0;
        if (!snapshotOf(v, pxs.data(), int32(pxs.size()), &w, &h)) return false;
        pxs.resize(std::size_t(w) * h);
        return writePng(dir + "/" + name + ".png", pxs.data(), w, h);
    }
    // sound through the plugin, so the meters and the flame have something to show
    void audio(double seconds, double amp, std::uint32_t seed = 1) {
        const int total = int(p.sr * seconds);
        Buf in(2, 512, false), out(2, 512, false);
        for (int done = 0; done < total; done += 512) { fillNoise(in, seed + std::uint32_t(done), amp); processBlock(p, in, out, 0, 512, nullptr); }
    }
    ParamID id(Ctx& c, const std::string& n) { return c.id(n); }
    void setPlain(Ctx& c, const std::string& name, double plain) { const ParamID i = c.id(name); p.setN(i, p.plainToN(i, plain)); }
    void settle() { hostp::pump(1000); }           // the "moved by the host" marks fade after 0.9 s
    double plain(Ctx& c, const std::string& name) { const ParamID i = c.id(name); return p.nToPlain(i, p.getN(i)); }
};

// canvas coordinates of the controls the tour clicks (the screen is 320 x 288)
namespace tour {
constexpr int kTabCarts = 35, kTabSound = 97, kTabCode = 159, kTabY = 280;
constexpr int kPresetNameX = 175, kPresetY = 12;
}

static void shotDir(const std::string& d) {
#if defined(_WIN32)
    CreateDirectoryA(d.c_str(), nullptr);
#else
    (void)!system(("mkdir -p '" + d + "'").c_str());
#endif
}

// The picture tour: every screen, driven through the real window, saved at a pixel size of 3 (960 x 864).
static void testShots(Ctx& c) {
    if (c.shots.empty()) return;
    if (!hostp::init(c.map)) { skip("shots: the picture tour", "no display or GUI session here"); return; }
    shotDir(c.shots);
    const std::string D = c.shots;
    int made = 0;
    auto S = [&](Rig& r, const std::string& name) { if (r.shot(name, D)) ++made; else fail("shots: " + name, "could not save the picture"); };
    Rig r;
    if (!r.create(c)) { fail("shots: create", "plugin did not start"); hostp::shutdown(); return; }
    r.setPlain(c, "A Filter", 1);          // Howl
    r.audio(0.4, 0.25);
    // ---- the boot, as it plays on a fresh window
    if (!r.open(1.5f, 0.0)) { fail("shots: open", "view did not attach"); r.destroy(); hostp::shutdown(); return; }
    r.at(0.10); S(r, "01_boot_spark");
    r.at(0.55); S(r, "02_boot_flame");
    r.at(0.95); S(r, "03_boot_name");
    r.at(1.20); S(r, "04_boot_ready");
    r.at(1.50);                                           // past the end: the boot gives way to the last page
    r.close();
    r.open(1.5f, 2.0);
    r.audio(0.2, 0.25);
    // ---- the carts: pick the slot's filter
    r.click(tour::kTabCarts, tour::kTabY);
    r.at(2.0); S(r, "05_picker_howl");
    r.click(8 + 104 * 2 + 48, 46 + 33);                    // the third cart: Prism
    r.move(8 + 104 * 1 + 48, 46 + 72 + 33);                // hover over MY SCRIPT: its banner shows
    r.at(2.1); S(r, "06_picker_hover_script");
    // ---- each filter's sound page at a low and a high resonance
    struct F { int pos; const char* name; };
    const F fs[4] = {{1, "howl"}, {2, "cascade"}, {3, "prism"}, {4, "squelch"}};
    int n = 7;
    for (const F& f : fs) {
        r.setPlain(c, "A Filter", f.pos);
        r.setPlain(c, "A Cutoff", 1000);
        r.click(tour::kTabSound, tour::kTabY);
        for (int hi = 0; hi < 2; ++hi) {
            r.setPlain(c, "A Resonance", hi ? 92 : 12);
            r.setPlain(c, "A Drive", hi ? 35 : 0);
            r.audio(0.3, 0.2, 7 + hi);
            r.settle();
            r.move(160, 30);
            r.at(3.0 + n); 
            char nm[64]; std::snprintf(nm, sizeof nm, "%02d_%s_%s_resonance", n++, f.name, hi ? "high" : "low");
            S(r, nm);
        }
    }
    // ---- the preset browser
    r.setPlain(c, "A Resonance", 40); r.setPlain(c, "A Drive", 0);
    r.click(tour::kPresetNameX, tour::kPresetY);
    r.settle();
    r.at(20.0); S(r, "15_presets");
    r.click(14 + 20, 48 + 12 + 5);                          // the first Howl preset
    r.audio(0.3, 0.2);
    r.settle();
    r.at(20.5); S(r, "16_after_preset");
    // ---- slot B, the output safety mark and the host moving a knob (automation)
    r.setPlain(c, "B Filter", 3);
    r.click(8 + 26 + 11, 28 + 6);                           // slot B tab
    r.at(21.0); S(r, "17_slot_b");
    r.click(8 + 11, 28 + 6);
    r.p.setN(c.id("A Cutoff"), 0.62);                       // as the host's automation does
    r.at(21.5); S(r, "18_automation");
    // ---- the code page
    r.click(tour::kTabCode, tour::kTabY);
    r.settle();
    r.at(22.0); S(r, "19_code_builtin");
    // ---- the player's own script: NEW from the template (good), then the same file with a mistake in it
    {
        ICinderTest* ct = nullptr;
        r.p.comp->queryInterface(ICinderTest::iid.data, reinterpret_cast<void**>(&ct));
        if (ct) {
            namespace fs = std::filesystem;
            std::error_code ec;
            const fs::path dir = fs::temp_directory_path(ec) / ("cinderbox_shots_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000));
            fs::create_directories(dir, ec);
            const std::string log = (dir / "launch.log").string(), folder = dir.string();
            ct->setFolder(folder.c_str()); ct->setLauncherLog(log.c_str()); ct->setPollMs(20);
            r.setPlain(c, "B Filter", 0);
            ct->doAction(2, 0);                                  // + NEW
            bool live = false;
            for (int k = 0; k < 400 && !live; ++k) { ct->waitScripts(500); live = ct->scriptState(0) == 1; }
            r.settle();
            r.audio(0.6, 0.25);
            if (live) {
                r.click(tour::kTabCode, tour::kTabY);
                r.at(23.0); S(r, "20_code_script_good");
                r.click(tour::kTabSound, tour::kTabY);
                r.audio(0.3, 0.25);
                r.settle();
                r.at(23.5); S(r, "21_my_script_sound");
                char pth[400]; ct->scriptPath(0, pth, sizeof pth);
                std::string text;
                { std::ifstream f(pth, std::ios::binary); text.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>()); }
                const std::string needle = "cutoff / rate;";
                const std::size_t at = text.find(needle);
                if (at != std::string::npos) text.replace(at, needle.size(), "cutoff / ;");
                const int64 rej = ct->scriptRejected();
                { std::ofstream f(pth, std::ios::binary | std::ios::trunc); f << text; }
                for (int k = 0; k < 400 && ct->scriptRejected() == rej; ++k) ct->waitScripts(500);
                r.audio(0.3, 0.25);
                r.click(tour::kTabCode, tour::kTabY);
                r.settle();
                r.at(24.0); S(r, "22_code_script_broken");
            } else fail("shots: the template script goes live", "state " + std::to_string(ct->scriptState(0)));
            ct->release();
        }
    }
    r.destroy();
    hostp::shutdown();
    check(made >= 21, "shots: the picture tour saved its pictures to " + D, std::to_string(made));
}

// host_script.inc - included by plugin_host.cpp: the player's own scripts, through the built plugin, with sound running.
// A script is a file in a temporary folder; the plugin watches it (test poll 20 ms) and swaps good versions in while the
// host keeps calling process(). Every claim has a control: a check that would pass for a plugin that did nothing is
// paired with one that must show the difference.
namespace scripttest {

// a mono-in-stereo sine through the plugin, remembered, so gain, lag and clicks can be read afterwards
struct Stream {
    Plugin& p;
    double phase {0};
    std::vector<double> in, out;
    explicit Stream(Plugin& pl) : p(pl) {}
    void run(double seconds, double amp = 0.3, double freq = 220.0, int block = 256) {
        const int total = int(p.sr * seconds);
        Buf bi(2, block, false), bo(2, block, false);
        for (int done = 0; done < total; done += block) {
            for (int i = 0; i < block; ++i) {
                const double v = amp * std::sin(phase); phase += 2 * kPi * freq / p.sr; if (phase > 2 * kPi) phase -= 2 * kPi;
                setSample(bi, 0, i, v); setSample(bi, 1, i, v);
            }
            processBlock(p, bi, bo, 0, block, nullptr);
            for (int i = 0; i < block; ++i) { in.push_back(sampleAt(bi, 0, i)); out.push_back(sampleAt(bo, 0, i)); }
        }
    }
    // the gain between the input and the output (which lags by `lag` samples), over the last `n` samples
    double gain(int n = 4000, int lag = kLat) const {
        const int e = int(out.size());
        double xy = 0, xx = 0;
        for (int i = e - n; i < e; ++i) { if (i - lag < 0) continue; xy += in[std::size_t(i - lag)] * out[std::size_t(i)]; xx += in[std::size_t(i - lag)] * in[std::size_t(i - lag)]; }
        return xx > 0 ? xy / xx : 0;
    }
    double maxStep(int from) const { double m = 0; for (std::size_t i = std::size_t(std::max(from, 1)); i < out.size(); ++i) m = std::max(m, std::fabs(out[i] - out[i - 1])); return m; }
    double peak(int from) const { double m = 0; for (std::size_t i = std::size_t(std::max(from, 0)); i < out.size(); ++i) m = std::max(m, std::fabs(out[i])); return m; }
    bool finite() const { for (double v : out) if (!(std::fabs(v) < 1e6)) return false; return true; }
};

// a script with the given process body for one sample x -> y (f32 and f64 entries)
static std::string src(const std::string& body, const std::string& globals = "", const std::string& extra = "") {
    std::string s = "// a test script\n" + globals + "\n@realtime\nfn process_f32(ctx: i64, frames: i64) -> void {\n"
        "    let channels: i64 = audio_get_num_input_channels(ctx);\n    let mut i: i64 = 0;\n    while (i < frames) {\n        let mut ch: i64 = 0;\n"
        "        while (ch < channels && ch < 2) {\n            let x: f32 = audio_load_sample(ctx, ch, i);\n            let mut y: f32 = x;\n" + body +
        "\n            audio_store_sample(ctx, ch, i, y);\n            ch = ch + 1;\n        }\n        i = i + 1;\n    }\n}\n" + extra;
    return s;
}
static std::string gainScript(const char* g) { return src(std::string("            y = x * ") + g + ";"); }

static ICinderTest* g_watched = nullptr;
static int64 g_rejBefore = 0, g_verBefore = 0;
static void put(const std::string& path, const std::string& text) {
    if (g_watched) { g_rejBefore = g_watched->scriptRejected(); g_verBefore = g_watched->scriptVersion(0); }
    std::ofstream f(path, std::ios::binary | std::ios::trunc); f << text; }
static std::string pathIn(const std::string& dir, const std::string& name) { return dir + "/" + name; }
// the file written last was refused (a counter, so an Error left from an earlier file does not count)
static bool waitRefused(ICinderTest* t, int ms = 20000) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < ms) {
        t->waitScripts(500);
        if (t->scriptRejected() > g_rejBefore && t->scriptState(0) == 2) return true;
    }
    return false;
}
static bool waitFor(ICinderTest* t, int slot, int state, int ms = 20000) {
    const auto t0 = std::chrono::steady_clock::now();
    while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < ms) {
        t->waitScripts(500);
        if (t->scriptState(slot) == state) return true;
    }
    return false;
}
static std::string msgOf(ICinderTest* t, int slot) { char b[256]; t->scriptMessage(slot, b, sizeof b); return b; }
static bool lowerHas(std::string hay, const char* needle) { for (auto& ch : hay) ch = char(std::tolower(static_cast<unsigned char>(ch))); return hay.find(needle) != std::string::npos; }

enum { kNone = 0, kLive = 1, kError = 2, kMissing = 3, kChanged = 4, kBlocked = 5, kStopped = 6 };

struct Fixture {
    Rig r;
    ICinderTest* t {nullptr};
    std::string dir;
    bool open(Ctx& c, const std::string& d) {
        dir = d;
        if (!r.create(c)) return false;
        r.p.comp->queryInterface(ICinderTest::iid.data, reinterpret_cast<void**>(&t));
        if (!t) return false;
        t->setFolder(dir.c_str());
        t->setPollMs(20);
        const std::string log = dir + "/launch.log";
        t->setLauncherLog(log.c_str());
        return true;
    }
    void close() { if (t) { t->release(); t = nullptr; } r.destroy(); }
};

static std::string tempDir(const std::string& tag) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path base = fs::temp_directory_path(ec);
    for (int n = 0; n < 1000; ++n) {
        const fs::path p = base / ("cinderbox_test_" + tag + "_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count() % 1000000) + "_" + std::to_string(n));
        if (fs::create_directory(p, ec)) return p.string();
    }
    return base.string();
}

} // namespace scripttest

static void testScripts(Ctx& c) {
    using namespace scripttest;
    const int threadsBefore = threadCount();
    const std::string dir = tempDir("scripts");
    Fixture f;
    if (!f.open(c, dir)) { fail("scripts: the plugin has the test interface", "no ICinderTest"); f.close(); return; }
    ICinderTest* t = f.t;
    g_watched = t;
    Plugin& p = f.r.p;
    check(t->ownScriptWorkerRunning() == 0, "scripts: a plugin with no script of the player's has no watcher thread");
    f.r.setPlain(c, "Limiter", 0);                 // the safety stage would hide a loud or broken script; the plugin's own checks are what is tested
    f.r.setPlain(c, "B Filter", 0);
    const std::string A = pathIn(dir, "a.ember");

    // ---- a good script plays: the controls come first (a script that does nothing, and one that halves the level)
    put(A, gainScript("1.0"));
    t->attachScript(0, A.c_str());
    p.setN(c.id("A Filter"), p.plainToN(c.id("A Filter"), 63));
    check(waitFor(t, 0, kLive), "scripts: a good file goes live", "state " + std::to_string(t->scriptState(0)) + " " + msgOf(t, 0));
    Stream s(p);
    s.run(0.5);
    const double g1 = s.gain();
    check(std::fabs(g1 - 1.0) < 0.02, "scripts: control, a script that passes the sound through measures a gain of 1", std::to_string(g1));
    check(t->ownScriptWorkerRunning() == 1, "scripts: the watcher thread exists once a script is attached");

    // ---- hot reload while sound runs: version 2 halves the level; the swap makes no click
    put(A, gainScript("0.5"));
    const std::size_t at = s.out.size();
    // keep the sound running while the watcher compiles and the engine swaps
    for (int k = 0; k < 4000 && t->scriptVersion(0) < 2; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    s.run(0.4);
    check(t->scriptVersion(0) == 2 && t->scriptState(0) == kLive, "scripts: a saved change replaces the running script", "version " + std::to_string(t->scriptVersion(0)));
    const double g2 = s.gain();
    check(std::fabs(g2 - 0.5) < 0.02, "scripts: the new version is the one heard (gain 0.5)", std::to_string(g2));
    const double step = s.maxStep(int(at));
    check(step < 0.03 && s.finite(), "scripts: the swap while playing makes no step in the sound", "largest step " + std::to_string(step));
    check(s.peak(int(at)) < 0.4, "scripts: the sound never exceeded the level of the old and new versions", std::to_string(s.peak(int(at))));

    // ---- a mistake: the compiler's line number, and the last good version keeps playing
    const std::size_t at2 = s.out.size();
    put(A, "// first line\n// second line\nfn process_f32(ctx: i64, frames: i64) -> void {\n    let x: i64 = ;\n}\n");
    check(waitRefused(t), "scripts: a file with a mistake is refused", "state " + std::to_string(t->scriptState(0)));
    s.run(0.3);
    const int ln = t->scriptErrorLine(0);
    check(ln == 4, "scripts: the error names the line of the mistake", "line " + std::to_string(ln) + " message " + msgOf(t, 0));
    check(!msgOf(t, 0).empty(), "scripts: the error has a message the player can read", msgOf(t, 0));
    check(std::fabs(s.gain(3000) - 0.5) < 0.02 && s.finite() && t->scriptVersion(0) == 2, "scripts: the last good version keeps playing through the mistake", std::to_string(s.gain(3000)));
    check(s.maxStep(int(at2)) < 0.03, "scripts: the mistake makes no click", std::to_string(s.maxStep(int(at2))));
    // control: the same file made right goes live again
    put(A, gainScript("0.25"));
    for (int k = 0; k < 4000 && t->scriptVersion(0) < 3; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    s.run(0.3);
    check(t->scriptState(0) == kLive && t->scriptVersion(0) == 3 && std::fabs(s.gain(3000) - 0.25) < 0.02, "scripts: control, the repaired file plays (gain 0.25)", std::to_string(s.gain(3000)));

    // ---- a loop that never ends: the budget stops it in the trial; the audio never waits for it
    put(A, std::string("// never ends\n@realtime\nfn process_f32(ctx: i64, frames: i64) -> void {\n    let mut n: i64 = 0;\n    while (1 == 1) { n = n + 1; }\n}\n"));
    check(waitRefused(t), "scripts: an endless loop is refused", "state " + std::to_string(t->scriptState(0)));
    const std::size_t a3 = s.out.size();
    const auto t0 = std::chrono::steady_clock::now();
    s.run(0.3);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    check(lowerHas(msgOf(t, 0), "too long"), "scripts: the message says it ran too long", msgOf(t, 0));
    check(std::fabs(s.gain(3000) - 0.25) < 0.02 && s.finite() && ms < 1500, "scripts: the sound goes on, on the last good version, while an endless loop is refused", std::to_string(s.gain(3000)) + " in " + std::to_string(ms) + " ms");
    check(s.maxStep(int(a3)) < 0.03, "scripts: refusing the endless loop makes no click");

    // ---- too slow, measured in budget units a sample (not in seconds): a heavy loop is refused, a light one with a control passes
    put(A, src("            let mut j: i64 = 0;\n            while (j < 7000) { j = j + 1; }\n            y = x * 0.9;"));
    check(waitRefused(t), "scripts: a script that costs too much per sample is refused", "state " + std::to_string(t->scriptState(0)));
    check(lowerHas(msgOf(t, 0), "too slow"), "scripts: the message says it is too slow, with the cost", msgOf(t, 0));
    s.run(0.2);
    check(std::fabs(s.gain(3000) - 0.25) < 0.02, "scripts: the last good version plays while a slow one is refused");
    put(A, src("            let mut j: i64 = 0;\n            while (j < 40) { j = j + 1; }\n            y = x * 0.9;"));
    for (int k = 0; k < 4000 && t->scriptState(0) != kLive; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    for (int k = 0; k < 4000 && t->scriptVersion(0) < 4; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    s.run(0.3);
    check(t->scriptState(0) == kLive && std::fabs(s.gain(3000) - 0.9) < 0.02, "scripts: control, a light loop of the same shape is accepted and heard", "state " + std::to_string(t->scriptState(0)) + " gain " + std::to_string(s.gain(3000)) + " " + msgOf(t, 0));
    check(t->scriptCost(0) > 500 && t->scriptCost(0) < 3000, "scripts: the cost shown is in budget units a sample", std::to_string(t->scriptCost(0)));

    // ---- a script that traps (index out of range) or returns garbage never reaches the speakers
    put(A, src("            tbl[i % 64] = x;\n            y = x;", "global tbl: f32[4] = [0.0, 0.0, 0.0, 0.0];\n"));
    check(waitRefused(t), "scripts: an index out of range is refused in the trial", "state " + std::to_string(t->scriptState(0)));
    check(lowerHas(msgOf(t, 0), "index"), "scripts: the message names the index mistake", msgOf(t, 0));
    put(A, src("            y = x * 1000000000000000000000000000000000000.0 * 1000000000000000000000000000000000000.0;"));
    check(waitRefused(t), "scripts: a script whose output is not a number is refused", "state " + std::to_string(t->scriptState(0)));
    s.run(0.2);
    check(std::fabs(s.gain(3000) - 0.9) < 0.02 && s.finite(), "scripts: the sound stays on the last good version after garbage was refused");
    // garbage that passes the trial's loose limit but is loud: the engine clamps it
    put(A, gainScript("60.0"));
    for (int k = 0; k < 4000 && t->scriptVersion(0) < 5; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    s.run(0.3);
    check(t->scriptVersion(0) == 5, "scripts: a very loud script is accepted by the trial (control for the clamp)", "version " + std::to_string(t->scriptVersion(0)));
    check(s.peak(int(s.out.size()) - 6000) <= 4.0001 && s.peak(int(s.out.size()) - 6000) > 3.0, "scripts: but its output is held to +-4", std::to_string(s.peak(int(s.out.size()) - 6000)));

    // ---- the project keeps the script: a deleted file plays the project's copy, and says so
    put(A, gainScript("0.5"));
    for (int k = 0; k < 4000 && t->scriptVersion(0) < 6; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    s.run(0.2);
    check(t->scriptVersion(0) == 6 && std::fabs(s.gain(3000) - 0.5) < 0.02, "scripts: back to a quiet script for the project test", std::to_string(s.gain(3000)));
    MemoryStream* st = new MemoryStream;
    check(p.comp->getState(st) == kResultOk, "scripts: the project state is saved");
    std::remove(A.c_str());
    check(waitFor(t, 0, kMissing), "scripts: a deleted file is noticed", "state " + std::to_string(t->scriptState(0)));
    s.run(0.2);
    check(std::fabs(s.gain(3000) - 0.5) < 0.02 && s.finite(), "scripts: a deleted file leaves the sound as it was", std::to_string(s.gain(3000)));
    check(lowerHas(msgOf(t, 0), "not found"), "scripts: the deleted file's message says so", msgOf(t, 0));

    // a new instance loading the project, with the file still deleted: the project's own copy plays
    {
        Fixture g;
        if (g.open(c, dir)) {
            g.r.setPlain(c, "Limiter", 0);
            st->rewind();
            check(g.r.p.comp->setState(st) == kResultOk, "scripts: a project with a script loads");
            g.r.p.setup(2, 48000, 512);               // starts the engine with the loaded values
            check(waitFor(g.t, 0, kMissing), "scripts: loaded project, file gone: reported missing", "state " + std::to_string(g.t->scriptState(0)));
            check(g.t->scriptVersion(0) >= 1, "scripts: loaded project, file gone: the project's copy compiled");
            Stream s2(g.r.p);
            s2.run(0.6);
            check(std::fabs(s2.gain(4000) - 0.5) < 0.02, "scripts: loaded project, file gone: the project's copy is what plays", std::to_string(s2.gain(4000)));
            char src2[4096]; g.t->scriptSource(0, src2, sizeof src2);
            check(std::string(src2) == gainScript("0.5"), "scripts: the project holds the script's text, byte for byte");
            // the file comes back different: the player is asked
            put(A, gainScript("0.125"));
            check(waitFor(g.t, 0, kChanged), "scripts: a file that differs from the project's copy is reported as changed", "state " + std::to_string(g.t->scriptState(0)));
            s2.run(0.4);
            check(std::fabs(s2.gain(3000) - 0.5) < 0.02, "scripts: a changed file does not replace the project's copy by itself (the project's copy still plays)", std::to_string(s2.gain(3000)));
            g.t->doAction(3 /* UseFile */, 0);
            for (int k = 0; k < 4000 && g.t->scriptVersion(0) < 2; ++k) { s2.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
            s2.run(0.4);
            check(g.t->scriptState(0) == kLive && std::fabs(s2.gain(3000) - 0.125) < 0.02, "scripts: USE THE FILE makes the file's version play", std::to_string(s2.gain(3000)));
            g.close();
        } else fail("scripts: second instance", "could not create");
    }
    st->release();

    // ---- EDIT A COPY of a built-in filter: a file appears, opens in the editor (logged here), compiles, and sounds like the built-in
    {
        Fixture g;
        if (g.open(c, pathIn(dir, "copyfolder"))) {
            g.r.setPlain(c, "Limiter", 0);
            g.r.setPlain(c, "A Filter", 1);          // Howl
            g.r.setPlain(c, "B Filter", 0);
            g.t->doAction(0 /* EditCopy */, 0);
            const std::string made = pathIn(pathIn(dir, "copyfolder"), "my_howl.ember");
            std::ifstream in(made, std::ios::binary);
            std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            check(!text.empty(), "scripts: EDIT A COPY writes a file in the player's folder", made);
            std::ifstream lg(pathIn(pathIn(dir, "copyfolder"), "launch.log"));
            std::string logged((std::istreambuf_iterator<char>(lg)), std::istreambuf_iterator<char>());
            check(logged.find("my_howl.ember") != std::string::npos, "scripts: EDIT A COPY asks the system to open it (logged, no editor started)", logged);
            bool clean = true; std::string which;
            for (const char* bad : {"korg", "ms-20", "ms20", "moog", "oberheim", "roland", "tb-303", "tb303", "yamaha", "sem "}) if (lowerHas(text, bad)) { clean = false; which = bad; }
            check(clean, "scripts: the copy of a built-in carries no maker's name", which);
            check(std::fabs(g.r.plain(c, "A Filter") - 63) < 0.5, "scripts: the slot now points at MY SCRIPT");
            check(waitFor(g.t, 0, kLive, 20000), "scripts: the copy of Howl compiles as the player's own script", "state " + std::to_string(g.t->scriptState(0)) + " " + msgOf(g.t, 0) + " line " + std::to_string(g.t->scriptErrorLine(0)) + " compiles " + std::to_string(g.t->scriptCompiles()) + " rejected " + std::to_string(g.t->scriptRejected()) + " worker " + std::to_string(g.t->ownScriptWorkerRunning()) + " path " + [&]{ char b[300]; g.t->scriptPath(0, b, sizeof b); return std::string(b); }());
            // it sounds like the built-in: render both from a fresh start with the same settings and compare
            Stream own(g.r.p);
            own.run(0.6, 0.3, 330.0);
            g.r.destroy();
            Fixture h;
            if (h.open(c, pathIn(dir, "copyfolder2"))) {
                h.r.setPlain(c, "Limiter", 0); h.r.setPlain(c, "A Filter", 1); h.r.setPlain(c, "B Filter", 0);
                Stream ref(h.r.p);
                ref.run(0.6, 0.3, 330.0);
                const double gr = ref.gain(4000), go = own.gain(4000);
                check(std::fabs(go - gr) < 0.03 && std::fabs(gr) > 0.05, "scripts: the copy plays like the built-in it came from", "built-in gain " + std::to_string(gr) + " copy " + std::to_string(go));
                h.close();
            }
            g.t->release(); g.t = nullptr;
        } else fail("scripts: copy fixture", "could not create");
    }

    // ---- a script that goes bad later, after the trial: not-a-number after 3 seconds of sound. The engine stops it, the safety
    // stage stays on (limiter at its ceiling), the sound stays finite, and the window is told it stopped.
    {
        Fixture g;
        if (g.open(c, pathIn(dir, "late"))) {
            const std::string L = pathIn(dir, "late.ember");
            put(L, src("            count = count + 1.0;\n            if (count > 150000.0) { y = x * 1000000000000000000000000000000000000.0 * 1000000000000000000000000000000000000.0; } else { y = x * 3.0; }",
                       "global count: f32 = 0.0;\n"));
            g.t->attachScript(0, L.c_str());
            g.r.p.setN(c.id("A Filter"), g.r.p.plainToN(c.id("A Filter"), 63));
            g.r.p.setN(c.id("B Filter"), g.r.p.plainToN(c.id("B Filter"), 0));
            check(waitFor(g.t, 0, kLive), "scripts: a script that turns bad only after the trial is accepted by it (control)", "state " + std::to_string(g.t->scriptState(0)) + " " + msgOf(g.t, 0));
            Stream gs(g.r.p);
            gs.run(1.0, 0.5, 220.0);
            const double ceil = std::pow(10.0, -1.0 / 20.0);
            check(gs.finite() && gs.peak(int(g.r.p.sr * 0.5)) <= ceil + 0.002 && gs.peak(int(g.r.p.sr * 0.5)) > 0.5, "scripts: a loud script is held at the limiter's ceiling (the safety stage is behind every script)", std::to_string(gs.peak(int(g.r.p.sr * 0.5))));
            const std::size_t before = gs.out.size();
            gs.run(3.0, 0.5, 220.0);
            check(g.t->engineTraps() >= 1, "scripts: a script that returns not-a-number later is stopped by the engine", std::to_string(g.t->engineTraps()));
            check(gs.finite() && gs.peak(int(before)) <= ceil + 0.002, "scripts: and nothing not-a-number or louder than the ceiling reached the output", std::to_string(gs.peak(int(before))));
            check(g.t->scriptState(0) == kStopped, "scripts: the window is told the script stopped", "state " + std::to_string(g.t->scriptState(0)));
            g.close();
        } else fail("scripts: late fixture", "could not create");
    }
    f.close();
    // the watcher thread ends with the plugin
    check(threadCount() <= threadsBefore, "scripts: no thread outlives the plugin (the watcher is joined)", std::to_string(threadCount()) + " vs " + std::to_string(threadsBefore));
}

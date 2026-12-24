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
    const int threadsAfter = threadCountSettled(threadsBefore);
    check(threadsAfter <= threadsBefore, "scripts: no thread outlives the plugin (the watcher is joined)", std::to_string(threadsAfter) + " vs " + std::to_string(threadsBefore));
}

// ---- hostile input: what a host or a saved project or a script may hand over that the plugin must survive -------------------------
// Each of these killed the host process before (exit 139); a crash here ends the run, so the check that follows is the proof.

// an input bus with fewer channels than the output, no buffers at all, a null channel pointer, or no input bus: silence

// ---- the cost limit at every studio rate. The four bundled filters, attached as MY SCRIPT, must go live and stay live at 44.1, 48, 96 and 192 kHz
// in both qualities; a script that cannot keep up must be stopped at each of those rates, by the trial or (when it was cheap in the trial) by the
// audio thread, in a few blocks, whatever the block size. Times are set against the real length of the sound.
static std::string readFileText(const std::string& path) { std::ifstream in(path, std::ios::binary); return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()); }

static void testScriptRates(Ctx& c) {
    using namespace scripttest;
    if (c.scripts.empty()) { skip("rates: bundled filters as scripts", "no --scripts folder given"); return; }
    const char* names[] = {"howl", "cascade", "prism", "squelch"};
    const double rates[] = {44100, 48000, 96000, 192000};
    const int qualities[] = {2 /* Good */, 1 /* Eco */};
    const char* qn[] = {"Good", "Eco"};
    // dear by units: a long loop (over the fixed ceiling at every rate). dear by the clock only: few units, but each pass calls the math library
    // many times (a unit is a pass or a call, not what the call costs); the trial refuses it by measured time, not by units.
    const std::string heavyUnits = src("            let mut j: i64 = 0;\n            while (j < 7500) { j = j + 1; }\n            y = x * 0.9;");
    const std::string heavyClock = src("            let mut j: i64 = 0;\n            let mut a: f64 = 0.5;\n            while (j < 1800) { a = tan_f64(a) + 0.5; j = j + 1; }\n            y = x * 0.9;\n            if (a > 1000000000.0) { y = 0.0; }");
    // cheap while the count is low, dear after: only the audio thread can see it; `unit` chooses a loop of passes or one of math calls
    auto dearLater = [](bool unit) {
        return src(std::string("            count = count + 1.0;\n            y = x * 0.5;\n            if (count > 60000.0) { let mut j: i64 = 0; let mut a: f64 = 0.5; ") +
                   (unit ? "while (j < 7500) { j = j + 1; }" : "while (j < 1800) { a = tan_f64(a) + 0.5; j = j + 1; }") + " if (a > 1000000000.0) { y = 0.0; } }", "global count: f32 = 0.0;\n");
    };
    const std::string dir = tempDir("rates");
    int machineSkips = 0;
    for (double rate : rates) {
        const std::string rl = std::to_string(int(rate)) + " Hz";
        for (int qi = 0; qi < 2; ++qi) {
            Fixture f;
            if (!f.r.create(c, rate, 512)) { fail("rates: the plugin starts at " + rl, "create"); continue; }
            f.r.p.comp->queryInterface(ICinderTest::iid.data, reinterpret_cast<void**>(&f.t));
            if (!f.t) { fail("rates: test interface", "none"); f.close(); continue; }
            ICinderTest* t = f.t; g_watched = t;
            t->setFolder(dir.c_str()); t->setPollMs(20);
            const std::string log = dir + "/launch.log"; t->setLauncherLog(log.c_str());
            Plugin& p = f.r.p;
            f.r.setPlain(c, "Limiter", 0); f.r.setPlain(c, "B Filter", 0); f.r.setPlain(c, "Quality", qualities[qi]);
            p.setN(c.id("A Filter"), p.plainToN(c.id("A Filter"), 63));
            const std::string tag = std::to_string(int(rate)) + qn[qi];
            double builtinLoad[4] = {};
            for (int bi_ = 1; bi_ <= 4; ++bi_) {          // for comparison: the built-in (compiled ahead of time) copy of each filter, same blocks
                p.setN(c.id("A Filter"), p.plainToN(c.id("A Filter"), bi_));
                Buf bi(2, 512, false), bo(2, 512, false);
                fillNoise(bi, 7, 0.3);
                for (int w = 0; w < 40; ++w) processBlock(p, bi, bo, 0, 512, nullptr);
                double total = 0; int blocks = 0;
                for (int done = 0; done < int(rate * 2); done += 512, ++blocks) { const double t0 = fp::workSeconds(); processBlock(p, bi, bo, 0, 512, nullptr); total += (fp::workSeconds() - t0) / (512.0 / rate); }
                builtinLoad[bi_ - 1] = total / std::max(blocks, 1);
                std::printf("INFO rates: built-in %s at %s, %s: %.3f of real time\n", names[bi_ - 1], rl.c_str(), qn[qi], builtinLoad[bi_ - 1]);
            }
            p.setN(c.id("A Filter"), p.plainToN(c.id("A Filter"), 63));
            for (int ni = 0; ni < 4; ++ni) {
                const char* nm = names[ni];
                const std::string label = std::string("rates: ") + nm + " as MY SCRIPT at " + rl + ", " + qn[qi];
                const std::string file = pathIn(dir, std::string(nm) + "_" + tag + ".ember");
                put(file, readFileText(c.scripts + "/" + nm + "_vst.ember"));
                t->attachScript(0, file.c_str());
                const bool live = waitFor(t, 0, kLive, 60000);
                // The control for a busy machine: the built-in (compiled ahead of time) copy of the same filter is the same work. If this
                // machine needs more than half of real time for THAT (the trial runs a script at extreme settings, which can cost twice the average), it cannot run
                // the script either, and the plugin is right to refuse it.
                if (!live && builtinLoad[ni] > 0.5) {
                    ++machineSkips;
                    skip(label + " goes live", "this machine takes " + std::to_string(builtinLoad[ni]) + " of real time for the built-in copy of the same filter; refused: " + msgOf(t, 0));
                    continue;
                }
                check(live, label + " goes live", "state " + std::to_string(t->scriptState(0)) + " " + msgOf(t, 0));
                if (!live) continue;
                // it stays live: three seconds of noise in blocks of 512, timed against their real length
                Buf bi(2, 512, false), bo(2, 512, false);
                fillNoise(bi, 7, 0.3);
                double total = 0; int blocks = 0;
                const int64 trapsBefore = t->engineTraps();
                for (int done = 0; done < int(rate * 3); done += 512, ++blocks) {
                    const double t0 = fp::workSeconds();
                    processBlock(p, bi, bo, 0, 512, nullptr);
                    total += (fp::workSeconds() - t0) / (512.0 / rate);
                }
                if (!(t->scriptState(0) == kLive && t->engineTraps() == trapsBefore) && builtinLoad[ni] > 0.5) {
                    ++machineSkips;
                    skip(label + " stays live", "this machine takes " + std::to_string(builtinLoad[ni]) + " of real time for the built-in copy of the same filter; stopped: " + msgOf(t, 0));
                    continue;
                }
                check(t->scriptState(0) == kLive && t->engineTraps() == trapsBefore, label + " stays live", "state " + std::to_string(t->scriptState(0)) + " " + msgOf(t, 0));
                std::printf("INFO %s: %.0f units a sample, trial load %.3f, three seconds at %.3f of real time\n", label.c_str(), t->scriptCost(0), t->scriptLoad(0), total / std::max(blocks, 1));
            }
            // a script that cannot keep up is refused in the trial, at this rate and quality; the sound stays on the last good version
            const std::string good = pathIn(dir, "good_" + tag + ".ember");
            put(good, gainScript("0.5"));
            t->attachScript(0, good.c_str());
            check(waitFor(t, 0, kLive, 60000), "rates: control, a light script goes live at " + rl + ", " + qn[qi], msgOf(t, 0));
            const std::string hu = pathIn(dir, "hu_" + tag + ".ember"), hc = pathIn(dir, "hc_" + tag + ".ember");
            put(hu, heavyUnits); t->attachScript(0, hu.c_str());
            check(waitRefused(t, 60000) && lowerHas(msgOf(t, 0), "too slow"), "rates: a script of too many units is refused at " + rl + ", " + qn[qi], msgOf(t, 0));
            put(hc, heavyClock); t->attachScript(0, hc.c_str());
            const bool refused = waitRefused(t, 60000);
            check(refused && lowerHas(msgOf(t, 0), "too slow") && t->scriptCost(0) < 150000.0, "rates: a script too slow for the clock but cheap in units is refused at " + rl + ", " + qn[qi], msgOf(t, 0));
            f.close();
        }
        // cheap in the trial, dear later: the audio thread stops it within a few blocks, in blocks of 512, and in blocks of 16 and 7
        const int blockSizes[] = {512, 16, 7};
        for (int unit = 0; unit < 2; ++unit) {
            for (int bsz : blockSizes) {
                Fixture f;
                const std::string label = std::string("rates: a script ") + (unit ? "of many units" : "slow on the clock") + ", cheap at first, at " + rl + ", blocks of " + std::to_string(bsz);
                if (!f.r.create(c, rate, 512)) { fail(label, "create"); continue; }
                f.r.p.comp->queryInterface(ICinderTest::iid.data, reinterpret_cast<void**>(&f.t));
                if (!f.t) { fail(label, "no test interface"); f.close(); continue; }
                ICinderTest* t = f.t; g_watched = t;
                t->setFolder(dir.c_str()); t->setPollMs(20);
                const std::string log = dir + "/launch.log"; t->setLauncherLog(log.c_str());
                Plugin& p = f.r.p;
                f.r.setPlain(c, "Limiter", 0); f.r.setPlain(c, "B Filter", 0);
                p.setN(c.id("A Filter"), p.plainToN(c.id("A Filter"), 63));
                const std::string file = pathIn(dir, "later_" + std::to_string(unit) + "_" + std::to_string(int(rate)) + "_" + std::to_string(bsz) + ".ember");
                put(file, dearLater(unit != 0));
                t->attachScript(0, file.c_str());
                if (!check(waitFor(t, 0, kLive, 60000), label + ": cheap in the trial, so accepted", msgOf(t, 0))) { f.close(); continue; }
                Buf bi(2, bsz, false), bo(2, bsz, false);
                fillNoise(bi, 9, 0.3);
                const int64 trapsBefore = t->engineTraps();
                // 60000 counts happen in about a second; the script turns dear after that. Blocks run until the engine stops it; the sound processed after
                // that point is counted: it may not exceed a few windows of sound.
                long blocksAfterDear = 0; bool stopped = false; double slowSeconds = 0;
                const long limitBlocks = long(rate * 6 / bsz);
                for (long k = 0; k < limitBlocks && !stopped; ++k) {
                    const double t0 = fp::workSeconds();
                    processBlock(p, bi, bo, 0, bsz, nullptr);
                    const double dt = fp::workSeconds() - t0;
                    if (double(k) * bsz > 60000.0 / 2.0) {          // count rises twice a sample (two channels) once a sample: 30000 samples
                        ++blocksAfterDear; if (dt > bsz / rate) slowSeconds += dt;
                    }
                    stopped = t->engineTraps() > trapsBefore;
                }
                check(stopped && t->scriptState(0) == kStopped && lowerHas(msgOf(t, 0), "too slow"), label + ": it is stopped, and the page says too slow", "state " + std::to_string(t->scriptState(0)) + " " + msgOf(t, 0));
                // the overrun in the blocks after it turned dear: the bucket allows 20 ms (or 4 blocks) of it, with a margin for the last call
                check(slowSeconds < 0.25, label + ": the time spent over the length of the sound before the stop stays small", std::to_string(slowSeconds) + " s over " + std::to_string(blocksAfterDear) + " blocks");
                f.close();
            }
        }
    }
    std::printf("INFO rates: %d bundled-filter cases skipped because this machine could not run the built-in copy either\n", machineSkips);
}

// ---- the host's own memory is not ours to judge. A music program grows by gigabytes when it loads a sample library; the engine's failsafe (abort when the process
// grew by 2 GiB) must never end it. The test host grows by 2.3 GiB of touched memory, with a script already live (the failsafe's baseline is taken at the first
// compile), then saves the script again, several times, while sound runs. A plugin without the fix kills this process with SIGABRT at the first save.
// The control: this host's own copy of the same library code, at its default limit, does see the growth as a breach (through a handler that counts instead of aborting).
static size_t availableMemoryKb() {
#if defined(_WIN32)
    MEMORYSTATUSEX m {}; m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? size_t(m.ullAvailPhys / 1024) : 0;
#elif defined(__APPLE__)
    unsigned long long total = 0; size_t len = sizeof total;
    return sysctlbyname("hw.memsize", &total, &len, nullptr, 0) == 0 ? size_t(total / 1024 / 4 * 3) : 0;   // three quarters of the RAM (macOS does not tell what is free)
#else
    std::ifstream in("/proc/meminfo"); std::string k; size_t v = 0, kb = 0;
    while (in >> k >> v) { if (k == "MemAvailable:") kb = v; in.ignore(1024, '\n'); }
    return kb;
#endif
}
static int g_hostHits = 0;
static void hostBreach(size_t, size_t, size_t, size_t) { ++g_hostHits; }

static void testHostMemory(Ctx& c) {
    using namespace scripttest;
    if (ember::safety::process_rss_kb() == 0) { skip("host memory: the host grows by more than 2 GiB", "the engine cannot measure this process's memory on this system, so its failsafe cannot fire"); return; }
    const size_t growMb = 2816;                       // at most 2.75 GiB: more than the 2 GiB of the failsafe
    if (availableMemoryKb() < (growMb + 1000) * 1024) { skip("host memory: the host grows by more than 2 GiB", "less than " + std::to_string(growMb + 1000) + " MiB of memory free on this machine"); return; }
    const std::string dir = tempDir("hostmem");
    Fixture f;
    if (!f.open(c, dir)) { fail("host memory: the plugin has the test interface", "no ICinderTest"); f.close(); return; }
    ICinderTest* t = f.t; g_watched = t;
    Plugin& p = f.r.p;
    f.r.setPlain(c, "Limiter", 0); f.r.setPlain(c, "B Filter", 0);
    const std::string A = pathIn(dir, "a.ember");
    put(A, gainScript("0.5"));
    t->attachScript(0, A.c_str());
    p.setN(c.id("A Filter"), p.plainToN(c.id("A Filter"), 63));
    if (!check(waitFor(t, 0, kLive), "host memory: a script is live before the host grows (the baseline of the failsafe is taken at its compile)", msgOf(t, 0))) { f.close(); return; }
    Stream s(p);
    s.run(0.3);
    // the control: this host's own copy of the failsafe, at its default limit and baselined now, sees the coming growth as a breach
    ember::safety::set_memory_failsafe_handler(hostBreach);
    ember::safety::set_memory_limit_kb(2ull * 1024 * 1024);
    ember::safety::check_memory_limit();
    // grow in chunks of 128 MiB until this process is 2.15 GiB above its size now (the host is already large after the earlier tests, and a system may keep
    // a page or two out of the count), but never by more than growMb
    const size_t rss0 = ember::safety::process_rss_kb();
    std::vector<std::unique_ptr<char[]>> chunks;
    size_t grownMb = 0;
    static char* volatile keep;
    try {
        while (grownMb < growMb && (grownMb < 2300 || ember::safety::process_rss_kb() < rss0 + size_t(2250) * 1024)) {
            const size_t n = size_t(128) << 20;
            chunks.emplace_back(new char[n]);
            char* q = chunks.back().get();
            // fill every page with values that do not compress (macOS compresses pages that hold little, and does not count them as resident)
            std::uint64_t x = 0x9E3779B97F4A7C15ull + grownMb;
            std::uint64_t* w = reinterpret_cast<std::uint64_t*>(q);
            for (size_t i = 0; i < n / 8; ++i) { x ^= x << 13; x ^= x >> 7; x ^= x << 17; w[i] = x; }
            keep = q;                                                                                           // keep the compiler from dropping the allocation
            grownMb += 128;
        }
    } catch (...) { skip("host memory: the host grows by more than 2 GiB", "the allocation was refused"); ember::safety::set_memory_failsafe_handler(nullptr); f.close(); return; }
    const size_t grownKb = ember::safety::process_rss_kb();
    ember::safety::check_memory_limit();
    if (grownKb < rss0 + size_t(2150) * 1024) skip("host memory: control, the same growth is past the engine's default limit", "this system did not count the memory as resident (rss " + std::to_string(grownKb / 1024) + " MiB, " + std::to_string(rss0 / 1024) + " MiB before: it compresses or swaps pages), so the engine's failsafe could not fire here either");
    else check(g_hostHits == 1, "host memory: control, the same growth is past the engine's default limit (it would have aborted)", "hits " + std::to_string(g_hostHits) + " rss " + std::to_string(grownKb / 1024) + " MiB, " + std::to_string(rss0 / 1024) + " MiB before");
    ember::safety::disable_memory_failsafe();         // the host's own copy of the library: it is not under test
    ember::safety::set_memory_failsafe_handler(nullptr);
    // now the plugin: save the script again (a compile and a trial, which check the failsafe), switch, and run sound
    for (int v = 2; v <= 4; ++v) {
        put(A, gainScript(v == 2 ? "0.25" : v == 3 ? "0.125" : "0.5"));
        for (int k = 0; k < 4000 && t->scriptVersion(0) < v; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    }
    s.run(0.4);
    check(t->scriptVersion(0) == 4 && t->scriptState(0) == kLive, "host memory: three more saves compile while the host is 2.3 GiB larger, and the script plays the newest", "version " + std::to_string(t->scriptVersion(0)) + " " + msgOf(t, 0));
    check(std::fabs(s.gain(3000) - 0.5) < 0.02 && s.finite(), "host memory: and the sound is right (gain 0.5)", std::to_string(s.gain(3000)));
    chunks.clear();
    f.close();
}

static void testShortInputBus(Ctx& c) {
    using namespace scripttest;
    Rig r;
    if (!r.create(c)) { fail("buses: create", "could not create"); r.destroy(); return; }
    Plugin& p = r.p;
    r.setPlain(c, "A Filter", 1);
    const int n = 256;
    Buf in(2, n, false), out(2, n, false);
    for (int i = 0; i < n; ++i) { setSample(in, 0, i, 0.3 * std::sin(i * 0.1)); setSample(in, 1, i, 0.3 * std::sin(i * 0.1)); }
    auto call = [&](AudioBusBuffers* bi, int numInputs, std::vector<float*>& po) {
        AudioBusBuffers bo; bo.numChannels = int32(po.size()); bo.channelBuffers32 = po.data(); bo.silenceFlags = 0;
        ProcessData d; d.processMode = kRealtime; d.symbolicSampleSize = kSample32; d.numSamples = n; d.numInputs = numInputs; d.numOutputs = 1;
        d.inputs = bi; d.outputs = &bo;
        return p.proc->process(d);
    };
    std::vector<float*> po {out.pf[0], out.pf[1]};
    std::vector<float*> pi {in.pf[0], in.pf[1]}, pone {in.pf[0]}, pnull {in.pf[0], nullptr};
    // the control: a whole input bus is read, and the plugin makes sound from it
    AudioBusBuffers whole; whole.numChannels = 2; whole.channelBuffers32 = pi.data();
    double pk = 0;
    for (int k = 0; k < 40; ++k) { call(&whole, 1, po); pk = std::max(pk, double(std::fabs(out.pf[0][n - 1]))); for (int i = 0; i < n; ++i) pk = std::max(pk, double(std::fabs(out.pf[0][i]))); }
    check(pk > 0.05, "buses: control, a whole input bus makes sound", std::to_string(pk));
    struct Case { const char* name; int numChannels; float** buffers; int numInputs; bool noBus; };
    const Case cases[] = {
        {"no input channels and a null buffer pointer", 0, nullptr, 1, false},
        {"one input channel for a stereo output", 1, pone.data(), 1, false},
        {"two input channels, the second pointer null", 2, pnull.data(), 1, false},
        {"two input channels and a null pointer array", 2, nullptr, 1, false},
        {"no input bus at all", 0, nullptr, 0, true},
    };
    for (const Case& k : cases) {
        AudioBusBuffers bi; bi.numChannels = k.numChannels; bi.channelBuffers32 = k.buffers; bi.silenceFlags = 0;
        bool ok = true;
        for (int b = 0; b < 400; ++b) {          // long enough for the ring of the filter to hold nothing from the loud calls before
            for (int i = 0; i < n; ++i) { out.pf[0][i] = 7.0f; out.pf[1][i] = 7.0f; }     // a marker: the plugin must write every sample
            ok = call(k.noBus ? nullptr : &bi, k.numInputs, po) == kResultOk && ok;
        }
        double last = 0; bool fin = true;
        for (int ch = 0; ch < 2; ++ch) for (int i = 0; i < n; ++i) { const double v = out.pf[ch][i]; last = std::max(last, std::fabs(v)); fin = fin && std::isfinite(v); }
        check(ok, std::string("buses: ") + k.name + ": the call returns ok");
        check(fin && last < 0.01, std::string("buses: ") + k.name + ": the output is silence, not garbage", std::to_string(last));
    }
    // a short OUTPUT bus is left alone (nothing to write into), still no crash
    {
        std::vector<float*> pone2 {out.pf[0]};
        AudioBusBuffers bo; bo.numChannels = 1; bo.channelBuffers32 = pone2.data();
        ProcessData d; d.processMode = kRealtime; d.symbolicSampleSize = kSample32; d.numSamples = n; d.numInputs = 1; d.numOutputs = 1; d.inputs = &whole; d.outputs = &bo;
        check(p.proc->process(d) == kResultOk, "buses: a one-channel output bus does not crash the plugin");
    }
    r.destroy();
}

static std::string readAll(const std::string& path) { std::ifstream in(path, std::ios::binary); return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>()); }

// scripts that pass a wrong first argument to an audio native, saved paths that are not scripts, a script that gets dear later,
// and the script version that plays after switching the slot away and back or changing the quality
static void testScriptSafety(Ctx& c) {
    using namespace scripttest;
    namespace fs = std::filesystem;
    const std::string dir = tempDir("safety");
    Fixture f;
    if (!f.open(c, dir)) { fail("safety: the plugin has the test interface", "no ICinderTest"); f.close(); return; }
    ICinderTest* t = f.t;
    g_watched = t;
    Plugin& p = f.r.p;
    f.r.setPlain(c, "Limiter", 0);
    f.r.setPlain(c, "B Filter", 0);
    const std::string A = pathIn(dir, "a.ember");
    auto live = [&](Stream& s, std::int64_t ver) { for (int k = 0; k < 4000 && t->scriptVersion(0) < ver; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); } s.run(0.4); };

    // ---- wrong first argument to the audio natives (a pointer made up by the script): refused, not a crash
    put(A, gainScript("1.0"));
    t->attachScript(0, A.c_str());
    p.setN(c.id("A Filter"), p.plainToN(c.id("A Filter"), 63));
    check(waitFor(t, 0, kLive), "safety: control, a good script goes live", msgOf(t, 0));
    Stream s(p);
    s.run(0.4);
    check(std::fabs(s.gain() - 1.0) < 0.02, "safety: control, it passes the sound through", std::to_string(s.gain()));
    const char* bad[] = {
        "            let x: f32 = audio_load_sample(i + 1, ch, ctx);\n            let mut y: f32 = x;\n            audio_store_sample(ctx, ch, i, y);",
        "            let x: f32 = audio_load_sample(ctx, ch, i);\n            audio_store_sample(i + 1, ch, ctx, x);\n            audio_store_sample(0 - 8, ch, i, x);",
        "            let x: f32 = audio_load_sample(ctx, ch, i);\n            let q: f32 = audio_get_parameter(12345, 0);\n            let b: i64 = audio_get_num_output_channels(99999) + audio_get_event_count(7);\n            audio_store_sample(ctx, ch, i, x);",
        "            let x: f32 = audio_load_sample(ctx, ch, i);\n            store_f32(305419896, 0, x);\n            let z: f32 = load_f32(305419896, 3);\n            audio_store_sample(ctx, ch, i, x);",
    };
    int version = 1;
    for (const char* body : bad) {
        const std::string scr = "// a script that hands a made-up pointer to a native\n@realtime\nfn process_f32(ctx: i64, frames: i64) -> void {\n    let mut i: i64 = 0;\n    while (i < frames) {\n        let mut ch: i64 = 0;\n        while (ch < 2) {\n" + std::string(body) + "\n            ch = ch + 1;\n        }\n        i = i + 1;\n    }\n}\n";
        put(A, scr);
        t->waitScripts(2000);
        for (int k = 0; k < 400; ++k) { s.run(0.05); std::this_thread::sleep_for(std::chrono::milliseconds(5)); if (t->scriptRejected() > g_rejBefore || t->scriptVersion(0) > version) break; }
        s.run(0.3);
        check(s.finite(), "safety: a made-up pointer given to a native does not take the host down, the output stays finite", std::string(body).substr(0, 60));
        version = int(t->scriptVersion(0));
    }
    // and the plugin carries on: a good script after the bad ones still goes live and is heard
    put(A, gainScript("0.5"));
    live(s, version + 1);
    check(t->scriptState(0) == kLive && std::fabs(s.gain(3000) - 0.5) < 0.02, "safety: after the made-up pointers a good script still plays", std::to_string(s.gain(3000)) + " " + msgOf(t, 0));
    const std::int64_t vGood = t->scriptVersion(0);

    // ---- the version that plays after the slot is switched away and back, and after a change of quality
    put(A, gainScript("0.25"));
    live(s, vGood + 1);
    check(std::fabs(s.gain(3000) - 0.25) < 0.02, "safety: control, the edited script plays (gain 0.25)", std::to_string(s.gain(3000)));
    // which bank holds the newest version depends on how many versions went before, so two edits are tried: one of the two lands
    // in the bank that the slot does not return to first
    const char* away[] = {"Empty", "Howl"};
    for (int round = 0; round < 2; ++round) {
        const double want = round == 0 ? 0.25 : 0.125;
        if (round == 1) { put(A, gainScript("0.125")); live(s, t->scriptVersion(0) + 1); check(std::fabs(s.gain(3000) - want) < 0.02, "safety: control, the second edit plays (gain 0.125)", std::to_string(s.gain(3000))); }
        for (int a = 0; a < 2; ++a) {
            f.r.setPlain(c, "A Filter", a == 0 ? 0 : 1);
            s.run(0.5);
            check(a == 0 ? std::fabs(s.gain(3000) - 1.0) < 0.05 : true, "safety: control, the slot really left the script (an empty slot passes the sound)", std::to_string(s.gain(3000)));
            f.r.setPlain(c, "A Filter", 63);
            s.run(0.6);
            check(std::fabs(s.gain(3000) - want) < 0.02, std::string("safety: back from ") + away[a] + " the NEW version plays (gain " + std::to_string(want) + "), not an old one", std::to_string(s.gain(3000)));
        }
    }
    const int qs[] = {2 /* Good */, 1 /* Eco */, 0 /* Auto */};
    const char* qn[] = {"Good", "Eco", "Auto"};
    for (int q = 0; q < 3; ++q) {
        f.r.setPlain(c, "Quality", qs[q]);
        s.run(0.5);
        check(std::fabs(s.gain(3000) - 0.125) < 0.02, std::string("safety: Quality ") + qn[q] + " leaves the live script playing (gain 0.125), not the dry sound", std::to_string(s.gain(3000)));
    }
    check(t->scriptState(0) == kLive, "safety: and the page still shows it live", msgOf(t, 0));

    // ---- a script that is cheap in the trial and dear later is stopped by the engine, which says why
    {
        const std::string D = pathIn(dir, "dear.ember");
        put(D, src("            count = count + 1.0;\n            y = x * 0.5;\n            if (count > 150000.0) { let mut j: i64 = 0; while (j < 7500) { j = j + 1; } }", "global count: f32 = 0.0;\n"));
        t->attachScript(0, D.c_str());
        check(waitFor(t, 0, kLive), "safety: a script that is cheap in the trial is accepted (control)", msgOf(t, 0));
        const int64 trapsBefore = t->engineTraps();
        Stream d(p);
        d.run(1.0);
        check(t->scriptState(0) == kLive && t->scriptCost(0) < 5000, "safety: control, it is cheap at first", std::to_string(t->scriptCost(0)));
        d.run(3.0);
        check(t->engineTraps() > trapsBefore && t->scriptState(0) == kStopped, "safety: a script that stays over the cost limit is stopped", "state " + std::to_string(t->scriptState(0)) + " " + msgOf(t, 0));
        check(lowerHas(msgOf(t, 0), "too slow"), "safety: and the message says too slow", msgOf(t, 0));
        d.run(0.5);
        check(d.finite() && std::fabs(d.gain(3000) - 1.0) < 0.05, "safety: the sound goes on dry after the stop", std::to_string(d.gain(3000)));
    }

    // ---- saved paths: only a plain .ember file is read, nothing is written to a path the player did not choose
    {
        const std::string sub = pathIn(dir, "planted_dir");
        fs::create_directory(sub);
        const std::string P = pathIn(sub, "planted.ember");
        put(P, gainScript("0.5"));
        Fixture g;
        if (g.open(c, pathIn(dir, "mine"))) {
            g.r.setPlain(c, "Limiter", 0);
            g.t->attachScript(0, P.c_str());
            check(waitFor(g.t, 0, kLive), "safety: control, the project's script goes live", msgOf(g.t, 0));
            MemoryStream* st = new MemoryStream;
            check(g.r.p.comp->getState(st) == kResultOk, "safety: the project is saved");
            g.close();
            { std::error_code rec; fs::remove(P, rec); fs::remove(sub, rec); }      // one file, then the empty folder: never a recursive remove
            check(!fs::exists(sub), "safety: control, the saved path and its folder are gone");
            Fixture h;
            if (h.open(c, pathIn(dir, "mine2"))) {
                st->rewind();
                check(h.r.p.comp->setState(st) == kResultOk, "safety: the project loads");
                h.r.p.setup(2, 48000, 512);
                check(waitFor(h.t, 0, kMissing), "safety: loaded, the file is missing", std::to_string(h.t->scriptState(0)));
                h.t->doAction(0 /* EditCopy */, 0);
                check(!fs::exists(P) && !fs::exists(sub), "safety: EDIT A COPY writes nothing to, and makes no folder at, the path the saved project named", P);
                std::string logged = readAll(pathIn(dir, "mine2/launch.log"));
                check(logged.find("planted") == std::string::npos, "safety: and the editor is not opened on that path", logged);
                check(fs::exists(pathIn(dir, "mine2")), "safety: the copy went to the player's own folder instead");
                h.close();
            }
            st->release();
        }
    }
    {
        // refused paths: each must read as an error, never be compiled, and OPEN IN MY EDITOR must not launch them
        struct Hostile { const char* name; std::string path; bool make; };
        const std::string big = pathIn(dir, "big.ember");
        { std::ofstream o(big, std::ios::binary); std::string line(1000, '/'); for (int k = 0; k < 3000; ++k) o << line << "\n"; }
        const std::string bat = pathIn(dir, "evil.bat");
        { std::ofstream o(bat); o << "echo hi\n"; }
        const std::string exe = pathIn(dir, "evil.exe");
        { std::ofstream o(exe); o << "MZ"; }
        std::vector<Hostile> hs = {
            {"a .bat file", bat, false}, {"an .exe file", exe, false}, {"a folder named like a script", pathIn(dir, "folder.ember"), true},
            {"a network name", "//server/share/x.ember", false}, {"a device", "/dev/zero", false}, {"no extension", pathIn(dir, "a"), false},
        };
#if !defined(_WIN32)
        const std::string link = pathIn(dir, "zero.ember");
        std::error_code ec; fs::create_symlink("/dev/zero", link, ec);
        if (!ec) hs.push_back({"a .ember name that points at /dev/zero", link, false});
#endif
        fs::create_directory(pathIn(dir, "folder.ember"));
        fs::create_directory(pathIn(dir, "hostile"));
        for (const Hostile& h : hs) {
            Fixture g;
            if (!g.open(c, pathIn(dir, "hostile"))) { fail("safety: hostile fixture", "could not create"); continue; }
            g.r.setPlain(c, "Limiter", 0);
            const auto t0 = std::chrono::steady_clock::now();
            g.t->attachScript(0, h.path.c_str());
            g.t->waitScripts(3000);
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            check(g.t->scriptState(0) == kError && g.t->scriptCompiles() == 0, std::string("safety: ") + h.name + " is refused and never compiled", "state " + std::to_string(g.t->scriptState(0)) + " " + msgOf(g.t, 0));
            check(ms < 5000, std::string("safety: ") + h.name + " is refused at once, nothing is read to the end", std::to_string(ms));
            std::remove(pathIn(pathIn(dir, "hostile"), "launch.log").c_str());
            g.t->doAction(1 /* OpenInEditor */, 0);
            check(readAll(pathIn(pathIn(dir, "hostile"), "launch.log")).empty(), std::string("safety: OPEN IN MY EDITOR does not launch ") + h.name);
            g.close();
        }
        // control: the same call on a plain .ember file does launch (so the checks above could have failed)
        {
            Fixture g;
            if (g.open(c, pathIn(dir, "hostile"))) {
                std::remove(pathIn(pathIn(dir, "hostile"), "launch.log").c_str());
                g.t->attachScript(0, A.c_str());
                g.t->doAction(1 /* OpenInEditor */, 0);
                check(readAll(pathIn(pathIn(dir, "hostile"), "launch.log")).find("a.ember") != std::string::npos, "safety: control, OPEN IN MY EDITOR launches a plain .ember file");
                g.close();
            }
        }
        // a script file over the size limit is refused as too big, read only up to the limit (control: a normal file is not)
        Fixture g;
        if (g.open(c, pathIn(dir, "hostile"))) {
            g.r.setPlain(c, "Limiter", 0);
            g.t->attachScript(0, big.c_str());
            g.t->waitScripts(3000);
            check(g.t->scriptState(0) == kError && lowerHas(msgOf(g.t, 0), "too big"), "safety: a file over the size limit is refused as too big", msgOf(g.t, 0));
            g.close();
        }
    }
    f.close();
}

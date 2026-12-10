// console_music.inc - the music sequencer and its six natives (42-47), included by console_device.cpp inside
// namespace ember::console. Contract: docs/planning/plan_MUSIC_KIT.md sections 2.3 and 2.4.
//
// The sequencer plays one tune. It reads no cart state, never touches the current voice, never calls rnd, never
// draws, never saves and charges no units; it only appends records to the audio queue after the cart's.

namespace {

constexpr uint8_t kSC[56] = {0, 2, 4, 5, 7, 9, 11, 0, 2, 3, 5, 7, 9, 10, 0, 1, 3, 5, 7, 8, 10, 0, 2, 4, 6, 7, 9, 11,
                             0, 2, 4, 5, 7, 9, 10, 0, 2, 3, 5, 7, 8, 10, 0, 2, 4, 5, 7, 9, 11, 0, 2, 3, 5, 7, 8, 10};
constexpr int kHZ[12] = {1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661, 1760, 1865, 1976};   // C6..B6 x 128 / 128
constexpr int kMusicQueue = kMaxAudioEvents + kMusicEvents;

int mhz(int m) { return ((kHZ[m % 12] << (m / 12)) + 64) >> 7; }
int mdeg(int mode, int d) { return kSC[mode * 7 + d % 7] + 12 * (d / 7); }

int lane_at(const Tune& t, int lane, int i) { return (i >= 0 && i < t.len[lane]) ? t.row[lane][i] : '-'; }
// Steps a note lasts: 1 plus the '.' that follow, '|' skipped, at most 16.
int lane_run(const Tune& t, int lane, int i) {
    int r = 1, j = i + 1;
    while (r < 16 && j < t.len[lane]) {
        const int c = t.row[lane][j];
        if (c == '.') ++r;
        else if (c != '|') break;
        ++j;
    }
    return r;
}

// One record: voice(w, v * mv / 15) then tone(f0, f1, ms). Nothing at volume 0 or when the queue is full.
void mu_emit(int w, int v, int f0, int f1, int ms) {
    Device& d = g_dev;
    const int vv = v * d.mu.mv / 15;
    if (vv <= 0 || d.aq_n >= kMusicQueue) return;
    int32_t* e = d.aq + d.aq_n * kAudioFields;
    e[0] = int32_t(clampi(w, 0, 4));
    e[1] = int32_t(clampi(f0, 20, 20000));
    e[2] = int32_t(clampi(f1, 20, 20000));
    e[3] = int32_t(clampi(ms, 1, 2000));
    e[4] = int32_t(clampi(vv, 0, 15));
    ++d.aq_n;
}
int mu_ms(int r) { return int(clampi(int64_t(r) * g_dev.mu.t.tps * 50 / 3 - 20, 30, 2000)); }
void mu_arp(int j) {
    Music& m = g_dev.mu;
    const int f = (j % 3 == 1) ? m.a1 : (j % 3 == 2) ? m.a2 : m.a0;
    int ms = m.ar * 50 / 3 - 20;
    if (ms < 10) ms = 10;
    mu_emit(1, 4, f, f, ms);
}
// One step tick: lead, bass, arpeggio note 0, kick, snare, hat.
void mu_step() {
    Music& m = g_dev.mu;
    const Tune& t = m.t;
    const int nb = t.bars;
    int s = m.s;
    if (s >= nb * 16) s = 0;
    m.s = (s + 1) % (nb * 16);
    m.last = s;
    const int i = s + s / 16;
    const int c = int(clampi(t.chords[s / 16] - '0', 0, 6));
    const int tm = t.key >= 6 ? 48 + t.key : 60 + t.key;
    const int ch = lane_at(t, 0, i);
    int dg = -1;
    if (ch >= '0' && ch <= '9') dg = ch - '0';
    if (ch >= 'a' && ch <= 'e') dg = ch - 'a' + 10;
    if (dg >= 0) {
        const int f = mhz(tm + mdeg(t.mode, dg));
        mu_emit(t.lw, t.lv, f, f, mu_ms(lane_run(t, 0, i)));
    }
    const int b = lane_at(t, 1, i);
    const int off = b == 'r' ? 0 : b == 't' ? 2 : b == 'f' ? 4 : b == 'o' ? 7 : -1;
    if (off >= 0) {
        const int f = mhz(36 + t.key + mdeg(t.mode, c + off));
        mu_emit(2, 10, f, f, mu_ms(lane_run(t, 1, i)));
    }
    const int a = lane_at(t, 2, i);
    if (a == '-') m.ar = 0;
    if (a >= '2' && a <= '4') m.ar = a - '0';
    if (m.ar > 0) {
        m.a0 = mhz(tm + mdeg(t.mode, c));
        m.a1 = mhz(tm + mdeg(t.mode, c + 2));
        m.a2 = mhz(tm + mdeg(t.mode, c + 4));
        if (m.q == 0) mu_arp(0);
    }
    if (m.q == 0) {
        const int dr = lane_at(t, 3, i) - '0';
        if (dr > 0 && dr < 8) {
            if (dr & 1) mu_emit(2, 12, 140, 45, 80);
            if (dr & 2) mu_emit(4, 9, 1400, 500, 90);
            if (dr & 4) mu_emit(4, 4, 9000, 9000, 25);
        }
    }
}

// ---- the tune text parser: no logging; on a reject it returns false with the one line of 2.3 in `err` ----
const char* const kKeyNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
const char* const kModeNames[8] = {"major", "dorian", "phrygian", "lydian", "mixolydian", "minor", "pentatonic",
                                   "minor_pentatonic"};
const char* const kWaveNames[4] = {"square", "pulse", "triangle", "saw"};
const char* const kLaneNames[5] = {"lead", "bass", "arp", "drums", "chords"};
struct Tok {
    const uint8_t* p;
    int n;
};
bool tok_is(const Tok& t, const char* w) { return int(std::strlen(w)) == t.n && std::memcmp(t.p, w, size_t(t.n)) == 0; }
int tok_num(const Tok& t) {   // a plain decimal of 1 to 4 digits, or -1
    if (t.n < 1 || t.n > 4) return -1;
    int v = 0;
    for (int i = 0; i < t.n; ++i) {
        if (t.p[i] < '0' || t.p[i] > '9') return -1;
        v = v * 10 + (t.p[i] - '0');
    }
    return v;
}
int tok_pick(const Tok& t, const char* const* names, int n) {   // a name of the table, or its index as digits
    for (int i = 0; i < n; ++i)
        if (tok_is(t, names[i])) return i;
    const int v = tok_num(t);
    return (v >= 0 && v < n) ? v : -1;
}
// 'x' for a printable byte (0x20..0x7e), else "byte 0xHH": a log line never echoes a byte outside ASCII.
std::string byte_echo(int c) {
    char b[16];
    if (c >= 32 && c < 127) std::snprintf(b, sizeof b, "'%c'", char(c));
    else std::snprintf(b, sizeof b, "byte 0x%02x", unsigned(c) & 255u);
    return b;
}

bool parse_tune(const uint8_t* p, int64_t len, Tune& t, std::string& err) {
    char msg[256];
    auto fail = [&](int line, const char* what) {
        std::snprintf(msg, sizeof msg, "music: line %d: %s", line, what);
        err = msg;
        return false;
    };
    auto fail_plain = [&](const std::string& what) {
        err = "music: " + what;
        return false;
    };
    if (!p || len <= 0) return fail_plain("empty tune");
    if (len > 4096) return fail_plain("tune too large (max 4096 bytes)");
    t = Tune{};
    bool head = false, seen[5] = {false, false, false, false, false};
    int line = 0;
    int64_t i = 0;
    std::string w;
    while (i < len) {
        int64_t e = i;
        while (e < len && p[e] != '\n') ++e;
        ++line;
        Tok tk[16];
        int nt = 0;
        for (int64_t j = i; j < e;) {
            while (j < e && (p[j] == ' ' || p[j] == '\t' || p[j] == '\r')) ++j;
            if (j >= e) break;
            int64_t k = j;
            while (k < e && p[k] != ' ' && p[k] != '\t' && p[k] != '\r') ++k;
            if (nt == 16) return fail(line, "too many words on the line");
            tk[nt++] = Tok{p + j, int(k - j)};
            j = k;
        }
        i = e + 1;
        if (nt == 0) continue;
        if (!head) {
            if (!tok_is(tk[0], "tune")) return fail(line, "the first line must start with 'tune <name>'");
            static const char* const kNameMsg = "the name must be a lowercase letter then up to 23 letters, digits or _";
            if (nt < 2 || tk[1].n > 24 || !(tk[1].p[0] >= 'a' && tk[1].p[0] <= 'z')) return fail(line, kNameMsg);
            for (int k = 0; k < tk[1].n; ++k) {
                const int c = tk[1].p[k];
                if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return fail(line, kNameMsg);
            }
            std::memcpy(t.name, tk[1].p, size_t(tk[1].n));
            t.name_len = tk[1].n;
            for (int k = 2; k < nt;) {
                if (k + 1 >= nt) return fail(line, "a header word needs a value");
                if (tok_is(tk[k], "tps")) {
                    const int v = tok_num(tk[k + 1]);
                    if (v < 2 || v > 30) return fail(line, "tps must be 2..30 (ticks per step; 10 = 90 bpm)");
                    t.tps = v;
                    k += 2;
                } else if (tok_is(tk[k], "key")) {
                    const int v = tok_pick(tk[k + 1], kKeyNames, 12);
                    if (v < 0) return fail(line, "key must be C C# D D# E F F# G G# A A# B (or 0..11)");
                    t.key = v;
                    k += 2;
                } else if (tok_is(tk[k], "mode")) {
                    const int v = tok_pick(tk[k + 1], kModeNames, 8);
                    if (v < 0)
                        return fail(line,
                                    "mode must be major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic (or 0..7)");
                    t.mode = v;
                    k += 2;
                } else if (tok_is(tk[k], "lead")) {
                    const int v = tok_pick(tk[k + 1], kWaveNames, 4);
                    const int vol = k + 2 < nt ? tok_num(tk[k + 2]) : -1;
                    if (v < 0 || vol < 1 || vol > 15)
                        return fail(line, "lead needs a wave (square pulse triangle saw) and a volume 1..15");
                    t.lw = v;
                    t.lv = vol;
                    k += 3;
                } else {
                    return fail(line, "unknown header word (use tps, key, mode, lead)");
                }
            }
            head = true;
            continue;
        }
        int lane = -1;
        for (int k = 0; k < 5; ++k)
            if (tok_is(tk[0], kLaneNames[k])) lane = k;
        if (lane < 0) return fail(line, "a line must start with lead, bass, arp, drums or chords");
        if (seen[lane]) return fail(line, (std::string(kLaneNames[lane]) + " is given twice").c_str());
        if (nt != 2) return fail(line, (std::string(kLaneNames[lane]) + " needs one row with no spaces").c_str());
        seen[lane] = true;
        const Tok& r = tk[1];
        if (lane == 4) {
            if (r.n < 1 || r.n > kMaxTuneBars) return fail(line, "chords needs 1 to 8 digits, one per bar");
            for (int k = 0; k < r.n; ++k) {
                if (r.p[k] < '0' || r.p[k] > '6') {
                    w = "chords: bar " + std::to_string(k + 1) + ": " + byte_echo(r.p[k]) + " is not a chord (use 0-6)";
                    return fail(line, w.c_str());
                }
                t.chords[k] = r.p[k];
            }
            t.bars = r.n;
            continue;
        }
        if (r.n > kTuneRow) return fail(line, (std::string(kLaneNames[lane]) + ": the row is longer than 8 bars").c_str());
        std::memcpy(t.row[lane], r.p, size_t(r.n));
        t.len[lane] = r.n;
    }
    if (!head) return fail_plain("empty tune");
    if (!seen[4]) return fail_plain("chords is missing (one digit 0-6 per bar)");
    static const char* const kSet[4] = {"0123456789abcde.-", "rtfo.-", "234.-", "01234567."};
    static const char* const kHelp[4] = {"is not a degree (use 0-9, a-e, . or -)",
                                         "is not a bass note (use r, t, f, o, . or -)",
                                         "is not an arpeggio code (use 2, 3, 4, . or -)",
                                         "is not a drum code (use 1-7, . or 0)"};
    const int need = t.bars * 17 - 1;
    for (int lane = 0; lane < 4; ++lane) {
        if (!seen[lane]) continue;
        if (t.len[lane] != need)
            return fail_plain(std::string(kLaneNames[lane]) + ": the row has " + std::to_string(t.len[lane]) +
                              " characters, need " + std::to_string(need) + " for " + std::to_string(t.bars) +
                              (t.bars == 1 ? " bar" : " bars"));
        for (int k = 0; k < t.len[lane]; ++k) {
            const int c = t.row[lane][k];
            if (k % 17 == 16) {
                if (c != '|')
                    return fail_plain(std::string(kLaneNames[lane]) + ", bar " + std::to_string(k / 17 + 1) +
                                      ": expected '|' between bars");
                continue;
            }
            if (c >= 32 && c < 127 && std::strchr(kSet[lane], c)) continue;
            return fail_plain(std::string(kLaneNames[lane]) + ", bar " + std::to_string(k / 17 + 1) + " step " +
                              std::to_string(k % 17 + 1) + ": " + byte_echo(c) + " " + kHelp[lane]);
        }
    }
    return true;
}

bool ring_has(const Music& m, uint32_t h, int64_t len) {
    for (int i = 0; i < m.ring_fill; ++i)
        if (m.ring_h[i] == h && m.ring_len[i] == len) return true;
    return false;
}

// ---- natives 42-47 ----
int64_t n_music(uint8_t* p, int64_t len) {
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    Music& m = g_dev.mu;
    Tune t;
    std::string err;
    if (!parse_tune(p, len, t, err)) {
        uint32_t h = 2166136261u;
        for (int64_t i = 0; i < len; ++i) {
            h ^= p[i];
            h *= 16777619u;
        }
        if (!ring_has(m, h, len)) {   // the hash only decides whether a line is logged
            log_str(err);
            m.ring_h[m.ring_n % 4] = h;
            m.ring_len[m.ring_n % 4] = int32_t(len);
            ++m.ring_n;
            if (m.ring_fill < 4) ++m.ring_fill;
        }
        return 0;   // whatever was playing plays on, unchanged
    }
    const bool same = m.on && t.name_len == m.t.name_len && std::memcmp(t.name, m.t.name, size_t(t.name_len)) == 0;
    m.t = t;
    if (!same) {
        m.s = 0;
        m.k = 0;
        m.ar = 0;
        m.last = -1;
        m.paused = false;
    }
    m.on = true;
    return 1;
}
void n_music_stop() {
    Music& m = g_dev.mu;
    m.on = false;
    m.paused = false;
    m.last = -1;
    m.q = 0;
}
void n_music_pause(int64_t on) { g_dev.mu.paused = (on != 0) && g_dev.mu.on; }
void n_music_volume(int64_t v) { g_dev.mu.mv = int(clampi(v, 0, 15)); }
void n_music_duck(int64_t ms) {
    Music& m = g_dev.mu;
    if (!m.on || m.paused) return;
    const int n = int(clampi(ms, 0, 10000) * 3 / 50 + 1);
    if (n > m.q) m.q = n;
}
int64_t n_music_pos() { return g_dev.mu.on ? g_dev.mu.last : -1; }

bool name_char(int c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }
// True when the source holds `tune`, then spaces, tabs or CRs, then exactly `name`, delimited on both sides.
bool source_names_tune(const char* src, size_t len, const Tune& t) {
    const size_t nl = size_t(t.name_len);
    for (size_t i = 0; i + 4 <= len; ++i) {
        if (std::memcmp(src + i, "tune", 4) != 0) continue;
        if (i > 0 && name_char(uint8_t(src[i - 1]))) continue;
        size_t j = i + 4;
        const size_t sp = j;
        while (j < len && (src[j] == ' ' || src[j] == '\t' || src[j] == '\r')) ++j;
        if (j == sp) continue;
        if (j + nl > len || std::memcmp(src + j, t.name, nl) != 0) continue;
        if (j + nl < len && name_char(uint8_t(src[j + nl]))) continue;
        return true;
    }
    return false;
}

}  // namespace

void device_music_tick() {
    Device& d = g_dev;
    d.aq_music = d.aq_n;
    Music& m = d.mu;
    if (!m.on || m.paused) return;
    const int tps = m.t.tps;
    if (m.q > 0) --m.q;
    const int kk = m.k % tps;
    m.k = (kk + 1) % tps;
    if (kk == 0) mu_step();
    else if (m.ar > 0 && m.q == 0 && kk % m.ar == 0 && kk + m.ar <= tps) mu_arp(kk / m.ar);
}

void device_music_hot_swap(const char* src, size_t len) {
    Music& m = g_dev.mu;
    for (int i = 0; i < 4; ++i) {
        m.ring_h[i] = 0;
        m.ring_len[i] = 0;
    }
    m.ring_n = 0;
    m.ring_fill = 0;
    if (m.on && !source_names_tune(src, len, m.t)) n_music_stop();   // the ghost rule
}

// console_music.inc - the music sequencer and its six natives (42-47), included by console_device.cpp inside
// namespace ember::console. Contract: docs/planning/plan_MUSIC_KIT.md sections 2.3 and 2.4.
//
// The sequencer plays one tune. It reads no cart state, never touches the current voice, never calls rnd, never
// draws, never saves and charges no units; it only appends records to the audio queue after the cart's.

namespace {

constexpr uint8_t kSC[56] = {0, 2, 4, 5, 7, 9, 11, 0, 2, 3, 5, 7, 9, 10, 0, 1, 3, 5, 7, 8, 10, 0, 2, 4, 6, 7, 9, 11,
                             0, 2, 4, 5, 7, 9, 10, 0, 2, 3, 5, 7, 8, 10, 0, 2, 4, 5, 7, 9, 11, 0, 2, 3, 5, 7, 8, 10};
constexpr uint8_t kModeMask[8] = {127, 127, 127, 127, 127, 127, 55, 93};
constexpr int kHZ[12] = {1047, 1109, 1175, 1245, 1319, 1397, 1480, 1568, 1661, 1760, 1865, 1976};   // C6..B6 x 128 / 128
constexpr int kMusicQueue = kMaxAudioEvents + kMusicEvents;
constexpr char kBassChars[4] = {'r', 't', 'f', 'o'};

int mhz(int m) {
    const int mm = int(clampi(m, 12, 107));
    return ((kHZ[mm % 12] << (mm / 12)) + 64) >> 7;
}
int mdeg(int mode, int d) { return kSC[mode * 7 + d % 7] + 12 * (d / 7); }

struct SecView {
    int tps, key, mode, lw, lv, bars, glide, bw, bv, dw, dv, pw, pv;
    const FilterSpec* flt;
    const MixSpec* mix;
    const uint8_t* row[5];
    const int* len;
    const uint8_t* chords;
    const VaryRule* vary;
    bool has_vary;
};

SecView sec_view(const Tune& t, int idx) {
    if (idx > 0 && idx <= t.alt_n) {
        const TuneSection& sc = t.alt[idx - 1];
        return SecView{sc.tps, sc.key, sc.mode, sc.lw, sc.lv, sc.bars, sc.glide, sc.bw, sc.bv, sc.dw, sc.dv, sc.pw, sc.pv,
                       sc.flt, &sc.mix,
                       {sc.row[0], sc.row[1], sc.row[2], sc.row[3], sc.row[4]},
                       sc.len, sc.chords, sc.vary, sc.has_vary};
    }
    return SecView{t.tps, t.key, t.mode, t.lw, t.lv, t.bars, t.glide, t.bw, t.bv, t.dw, t.dv, t.pw, t.pv,
                   t.flt, &t.mix,
                   {t.row[0], t.row[1], t.row[2], t.row[3], t.row[4]},
                   t.len, t.chords, t.vary, t.has_vary};
}

int sv_at(const SecView& sv, int lane, int i) { return (i >= 0 && i < sv.len[lane]) ? sv.row[lane][i] : '-'; }
// Steps a note lasts: 1 plus the holds that follow ('.', and '~' in the lead row), '|' skipped, at most 16. `last` (when
// given) is the byte of the note's final step: '~' means the note is slurred into the next (plan_MUSIC_SLIDE 3.1).
int sv_run(const SecView& sv, int lane, int i, int* last = nullptr) {
    int r = 1, j = i + 1, lb = lane >= 0 && i >= 0 && i < sv.len[lane] ? sv.row[lane][i] : '-';
    while (r < 16 && j < sv.len[lane]) {
        const int c = sv.row[lane][j];
        if (c == '.' || c == '~') { ++r; lb = c; }
        else if (c != '|') break;
        ++j;
    }
    if (last) *last = lb;
    return r;
}

// ---- deterministic systematic variation engine (pure uint32_t PRNG, zero cart state) ----
struct VaryRng {
    uint32_t s;
    explicit VaryRng(uint32_t seed) : s(seed ? seed : 0x9e3779b9u) {}
    uint32_t next() {
        s += 0x9e3779b9u;
        uint32_t z = s;
        z = (z ^ (z >> 16)) * 0x85ebca6bu;
        z = (z ^ (z >> 13)) * 0xc2b2ae35u;
        return z ^ (z >> 16);
    }
    int range(int n) { return n > 0 ? int(next() % uint32_t(n)) : 0; }
};

uint16_t vary_fnv_name(const char* name, int n) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; ++i) {
        h ^= uint8_t(name[i]);
        h *= 16777619u;
    }
    return uint16_t(h % 10000u);
}

uint32_t vary_mix_seed(uint32_t base_seed, int lane, uint32_t gen, int bar) {
    uint32_t h = 2166136261u;
    const uint32_t parts[4] = {base_seed, uint32_t(lane + 1), gen, uint32_t(bar + 1)};
    for (int k = 0; k < 4; ++k) {
        const uint32_t v = parts[k];
        for (int b = 0; b < 4; ++b) {
            h ^= (v >> (b * 8)) & 0xffu;
            h *= 16777619u;
        }
    }
    return h;
}

uint32_t vary_gen(const VaryRule& vr, uint32_t bar_idx) {
    if (vr.every == 0) return 0;
    const uint32_t x = vr.every;
    const uint32_t y = vr.for_bars;
    if (y == 0) return bar_idx / x;
    const uint32_t cyc = x + y;
    if (bar_idx % cyc < x) return 0;
    return bar_idx / cyc + 1;
}

int vary_lead_deg(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'e') return c - 'a' + 10;
    return -1;
}
uint8_t vary_deg_char(int d) {
    d = int(clampi(d, 0, 14));
    return uint8_t(d < 10 ? ('0' + d) : ('a' + (d - 10)));
}
int vary_bass_idx(uint8_t c) {
    return c == 'r' ? 0 : c == 't' ? 1 : c == 'f' ? 2 : c == 'o' ? 3 : -1;
}
int vary_drum_bits(uint8_t c) { return (c >= '1' && c <= '7') ? (c - '0') : 0; }
uint8_t vary_drum_char(int v) { return (v & 7) ? uint8_t('0' + (v & 7)) : uint8_t('.'); }
bool vary_in_mask(int mode, int d) { return ((kModeMask[mode & 7] >> (d % 7)) & 1) != 0; }
bool vary_is_chord(int d, int c) {
    const int r = d % 7;
    return r == (c % 7) || r == ((c + 2) % 7) || r == ((c + 4) % 7);
}
int vary_snap_scale(int mode, int d, int pref_dir) {
    d = int(clampi(d, 0, 14));
    if (vary_in_mask(mode, d)) return d;
    const int dir = pref_dir >= 0 ? 1 : -1;
    for (int off = 1; off <= 7; ++off) {
        const int a = d + dir * off;
        if (a >= 0 && a <= 14 && vary_in_mask(mode, a)) return a;
        const int b = d - dir * off;
        if (b >= 0 && b <= 14 && vary_in_mask(mode, b)) return b;
    }
    return d;
}
int vary_snap_chord(int mode, int d, int c) {
    static const int kSearch[7] = {0, -1, 1, -2, 2, -3, 3};
    d = int(clampi(d, 0, 14));
    for (int k = 0; k < 7; ++k) {
        const int dd = d + kSearch[k];
        if (dd >= 0 && dd <= 14 && vary_in_mask(mode, dd) && vary_is_chord(dd, c)) return dd;
    }
    return vary_snap_scale(mode, d, 1);
}
int vary_scale_step(int mode, int d, int delta) {
    d = vary_snap_scale(mode, d, delta >= 0 ? 1 : -1);
    const int dir = delta >= 0 ? 1 : -1;
    const int steps = delta >= 0 ? delta : -delta;
    for (int s = 0; s < steps; ++s) {
        int cur = d + dir;
        while (cur >= 0 && cur <= 14 && !vary_in_mask(mode, cur)) cur += dir;
        if (cur >= 0 && cur <= 14) d = cur;
        else break;
    }
    return d;
}
void vary_permute_cells(const uint8_t in[16], uint8_t out[16], const int perm[4]) {
    for (int cell = 0; cell < 4; ++cell) {
        const int src = perm[cell] * 4;
        const int dst = cell * 4;
        for (int k = 0; k < 4; ++k) out[dst + k] = in[src + k];
    }
}
bool vary_bar_has_events(int lane, const uint8_t orig[16]) {
    for (int i = 0; i < 16; ++i) {
        if (lane == 0 && vary_lead_deg(orig[i]) >= 0) return true;
        if (lane == 1 && vary_bass_idx(orig[i]) >= 0) return true;
        if (lane == 2 && orig[i] >= '2' && orig[i] <= '4') return true;
        if (lane == 3 && vary_drum_bits(orig[i]) > 0) return true;
    }
    return false;
}

// plan_MUSIC_SLIDE 3.4: after the lead of a varied bar is made, a '~' whose next step in the bar is not a degree becomes a
// plain hold. A '~' at step 15 stays: the runtime rule resolves it against the next bar's first step.
void vary_fix_slurs(uint8_t out[16]) {
    for (int i = 0; i < 15; ++i)
        if (out[i] == '~' && vary_lead_deg(out[i + 1]) < 0) out[i] = '.';
}

void vary_generate_bar_sec(const SecView& sv, int mode_eff, const VaryRule& vr, int lane, int bar, uint32_t gen,
                           uint8_t out[16]) {
    const int base = bar * 17;
    uint8_t orig[16];
    for (int i = 0; i < 16; ++i) {
        orig[i] = uint8_t(sv_at(sv, lane, base + i));
        out[i] = orig[i];
    }
    if (sv.len[lane] == 0 || gen == 0 || !vary_bar_has_events(lane, orig)) return;

    const int mode = mode_eff & 7;
    const int c = int(clampi(sv.chords[bar] - '0', 0, 6));
    const uint32_t seed = vr.seed;
    VaryRng rng(vary_mix_seed(seed, lane, gen, bar));

    if (vr.mode == 0) {
        // ---- scramble: musically-aware pitch or beat-cell permutation ----
        if (lane == 0) {
            int pos[16], deg[16], n = 0;
            for (int i = 0; i < 16; ++i) {
                const int d = vary_lead_deg(orig[i]);
                if (d >= 0) { pos[n] = i; deg[n] = d; ++n; }
            }
            if (n == 1) {
                static const int kOff[4] = {2, -2, 4, 7};
                int nd = vary_snap_chord(mode, vary_scale_step(mode, deg[0], kOff[rng.range(4)]), c);
                if (nd == deg[0]) nd = vary_snap_chord(mode, vary_scale_step(mode, deg[0], deg[0] < 7 ? 3 : -3), c);
                out[pos[0]] = vary_deg_char(nd);
            } else if (rng.range(2) == 0) {
                int pdeg[16];
                for (int i = 0; i < n; ++i) pdeg[i] = deg[i];
                for (int i = n - 1; i > 0; --i) {
                    const int j = rng.range(i + 1);
                    const int tmp = pdeg[i]; pdeg[i] = pdeg[j]; pdeg[j] = tmp;
                }
                bool same = true;
                for (int i = 0; i < n; ++i) if (pdeg[i] != deg[i]) { same = false; break; }
                if (same) {
                    const int rot = 1 + rng.range(n - 1);
                    for (int i = 0; i < n; ++i) pdeg[i] = deg[(i + rot) % n];
                }
                for (int i = 0; i < n; ++i) {
                    int d = pdeg[i];
                    if (pos[i] % 4 == 0) d = vary_snap_chord(mode, d, c);
                    out[pos[i]] = vary_deg_char(d);
                }
            } else {
                int perm[4] = {0, 1, 2, 3};
                const int start = (rng.range(3) == 0) ? 1 : 0;
                for (int i = 3; i > start; --i) {
                    const int j = start + rng.range(i - start + 1);
                    const int tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp;
                }
                if (perm[0] == 0 && perm[1] == 1 && perm[2] == 2 && perm[3] == 3) { perm[1] = 3; perm[3] = 1; }
                vary_permute_cells(orig, out, perm);
                if (out[0] == '.') out[0] = vary_deg_char(vary_snap_chord(mode, deg[0], c));
                for (int st = 0; st < 16; st += 4) {
                    const int d = vary_lead_deg(out[st]);
                    if (d >= 0) out[st] = vary_deg_char(vary_snap_chord(mode, d, c));
                }
            }
        } else if (lane == 1) {
            int pos[16], bi[16], n = 0;
            for (int i = 0; i < 16; ++i) {
                const int b = vary_bass_idx(orig[i]);
                if (b >= 0) { pos[n] = i; bi[n] = b; ++n; }
            }
            if (n == 1) {
                if (pos[0] == 0) out[8] = uint8_t(kBassChars[1 + rng.range(3)]);
                else out[pos[0]] = uint8_t(kBassChars[(bi[0] + 1 + rng.range(3)) % 4]);
            } else {
                int pbi[16];
                for (int i = 0; i < n; ++i) pbi[i] = bi[i];
                const int start = (pos[0] == 0 && orig[0] == 'r' && rng.range(2) == 0) ? 1 : 0;
                for (int i = n - 1; i > start; --i) {
                    const int j = start + rng.range(i - start + 1);
                    const int tmp = pbi[i]; pbi[i] = pbi[j]; pbi[j] = tmp;
                }
                for (int i = 0; i < n; ++i) out[pos[i]] = uint8_t(kBassChars[pbi[i]]);
                if (std::memcmp(out, orig, 16) == 0) {
                    out[pos[n - 1]] = uint8_t(kBassChars[(bi[n - 1] + 1 + rng.range(3)) % 4]);
                }
            }
        } else if (lane == 2) {
            for (int i = 0; i < 16; ++i) {
                if (orig[i] >= '2' && orig[i] <= '4') {
                    const int cur = orig[i] - '2';
                    out[i] = uint8_t('2' + ((cur + 1 + rng.range(2)) % 3));
                }
            }
            if (rng.range(2) == 0) {
                const int cut = rng.range(2) ? 8 : 12;
                out[cut] = (rng.range(2) == 0) ? uint8_t('-') : uint8_t('2' + rng.range(3));
            }
        } else {
            int perm[4] = {0, 1, 2, 3};
            const int start = (rng.range(3) == 0) ? 0 : 1;
            for (int i = 3; i > start; --i) {
                const int j = start + rng.range(i - start + 1);
                const int tmp = perm[i]; perm[i] = perm[j]; perm[j] = tmp;
            }
            if (perm[0] == 0 && perm[1] == 1 && perm[2] == 2 && perm[3] == 3) { perm[1] = 2; perm[2] = 1; }
            vary_permute_cells(orig, out, perm);
            if (std::memcmp(out, orig, 16) == 0) {
                const int bit = rng.range(2) ? 4 : 1;
                out[14] = vary_drum_char(vary_drum_bits(out[14]) ^ bit);
                if (rng.range(2) == 0) out[6] = vary_drum_char(vary_drum_bits(out[6]) ^ 4);
            }
        }
    } else if (vr.mode == 1) {
        // ---- motif: transposition, inversion, retrograde, call-response with strong-beat chord anchoring ----
        const int op = rng.range(4);
        if (lane == 0) {
            int pos[16], deg[16], n = 0;
            for (int i = 0; i < 16; ++i) {
                const int d = vary_lead_deg(orig[i]);
                if (d >= 0) { pos[n] = i; deg[n] = d; ++n; }
            }
            static const int kTr[6] = {-2, -1, 1, 2, 3, -3};
            const int tr = kTr[rng.range(6)];
            const int tr2 = kTr[rng.range(6)];
            const int pivot = deg[0];
            for (int i = 0; i < n; ++i) {
                int d = deg[i];
                if (op == 0) d = vary_scale_step(mode, deg[i], tr);
                else if (op == 1) d = vary_snap_scale(mode, 2 * pivot - deg[i], deg[i] > pivot ? -1 : 1);
                else if (op == 2) d = (n > 1) ? deg[n - 1 - i] : vary_scale_step(mode, deg[0], tr);
                else d = vary_scale_step(mode, deg[i], pos[i] < 8 ? tr : tr2);
                if (pos[i] % 4 == 0) d = vary_snap_chord(mode, d, c);
                out[pos[i]] = vary_deg_char(d);
            }
            if (std::memcmp(out, orig, 16) == 0) {
                for (int i = 0; i < n; ++i) {
                    int d = vary_scale_step(mode, deg[i], tr);
                    if (pos[i] % 4 == 0) d = vary_snap_chord(mode, d, c);
                    out[pos[i]] = vary_deg_char(d);
                }
            }
        } else if (lane == 1) {
            int pos[16], bi[16], n = 0;
            for (int i = 0; i < 16; ++i) {
                const int b = vary_bass_idx(orig[i]);
                if (b >= 0) { pos[n] = i; bi[n] = b; ++n; }
            }
            const int sh = 1 + rng.range(3);
            for (int i = 0; i < n; ++i) {
                int nb = bi[i];
                if (op == 0) nb = (bi[i] + sh) % 4;
                else if (op == 1) nb = 3 - bi[i];
                else if (op == 2) nb = (n > 1) ? bi[n - 1 - i] : ((bi[0] + sh) % 4);
                else nb = (pos[i] < 8) ? bi[i] : ((bi[i] + sh) % 4);
                if (pos[i] == 0) nb = (op == 0 && sh == 3) ? 3 : 0;
                out[pos[i]] = uint8_t(kBassChars[nb]);
            }
            if (std::memcmp(out, orig, 16) == 0) {
                if (n > 1) out[pos[n - 1]] = uint8_t(kBassChars[(bi[n - 1] + sh) % 4]);
                else out[8] = uint8_t(kBassChars[1 + rng.range(3)]);
            }
        } else if (lane == 2) {
            int r0 = 3;
            for (int i = 0; i < 16; ++i) if (orig[i] >= '2' && orig[i] <= '4') { r0 = orig[i] - '0'; break; }
            if (op == 0) out[0] = uint8_t('2' + ((r0 - 2 + 1 + rng.range(2)) % 3));
            else if (op == 1) { out[0] = uint8_t('0' + r0); out[8] = uint8_t('2' + ((r0 - 2 + 1) % 3)); }
            else if (op == 2) { out[0] = uint8_t('0' + r0); out[8] = '-'; out[12] = uint8_t('0' + r0); }
            else { out[0] = uint8_t('0' + r0); out[12] = '2'; }
        } else {
            if (op == 0) { const int p[4] = {0, 3, 2, 1}; vary_permute_cells(orig, out, p); }
            else if (op == 1) { const int p[4] = {2, 3, 0, 1}; vary_permute_cells(orig, out, p); }
            else if (op == 2) {
                for (int st = 1; st < 16; ++st) {
                    if (st % 4 == 0) continue;
                    const int v = vary_drum_bits(orig[st]);
                    if (v & 6) {
                        int nv = v & 1;
                        if (v & 2) nv |= 4;
                        if (v & 4) nv |= 2;
                        out[st] = vary_drum_char(nv);
                    }
                }
            } else {
                for (int st = 8; st < 16; st += 2) out[st] = vary_drum_char(vary_drum_bits(orig[st]) | 4);
            }
            if (std::memcmp(out, orig, 16) == 0) {
                const int p[4] = {2, 3, 0, 1};
                vary_permute_cells(orig, out, p);
            }
            if (std::memcmp(out, orig, 16) == 0) {
                out[6] = vary_drum_char(vary_drum_bits(out[6]) ^ 4);
                out[14] = vary_drum_char(vary_drum_bits(out[14]) ^ (rng.range(2) ? 2 : 1));
            }
        }
    } else if (vr.mode == 2) {
        // ---- ornament: preserve strong-beat anchors, add passing/neighbor/octave runs on weak steps ----
        if (lane == 0) {
            if (rng.range(4) == 0) {
                const int bs = rng.range(2) ? 8 : 12;
                const int d = vary_lead_deg(orig[bs]);
                if (d >= 0) {
                    if (d + 7 <= 14 && vary_in_mask(mode, d + 7)) out[bs] = vary_deg_char(d + 7);
                    else if (d >= 7 && vary_in_mask(mode, d - 7)) out[bs] = vary_deg_char(d - 7);
                }
            }
            int cur_d = -1, added = 0, first_cand = -1, first_cur = -1;
            for (int st = 0; st < 16; ++st) {
                const int d = vary_lead_deg(orig[st]);
                if (d >= 0) { cur_d = d; continue; }
                if (st % 4 == 0 || orig[st] != '.' || cur_d < 0) continue;
                if (first_cand < 0) { first_cand = st; first_cur = cur_d; }
                if (added >= 4 || rng.range(100) >= 48) continue;
                int next_d = -1;
                for (int j = st + 1; j < 16; ++j) {
                    const int jd = vary_lead_deg(orig[j]);
                    if (jd >= 0) { next_d = jd; break; }
                }
                const int kind = rng.range(3);
                int od = cur_d;
                if (kind == 0) {
                    const int dir = (next_d >= 0 && next_d != cur_d) ? (next_d > cur_d ? 1 : -1) : 1;
                    od = vary_scale_step(mode, cur_d, dir);
                } else if (kind == 1) {
                    od = vary_scale_step(mode, cur_d, rng.range(2) ? 1 : -1);
                } else {
                    if (cur_d + 7 <= 14 && vary_in_mask(mode, cur_d + 7)) od = cur_d + 7;
                    else if (cur_d >= 7 && vary_in_mask(mode, cur_d - 7)) od = cur_d - 7;
                    else od = vary_snap_chord(mode, vary_scale_step(mode, cur_d, 2), c);
                }
                out[st] = vary_deg_char(od);
                ++added;
            }
            if (added == 0 && first_cand >= 0) {
                out[first_cand] = vary_deg_char(vary_scale_step(mode, first_cur, rng.range(2) ? 1 : -1));
            }
        } else if (lane == 1) {
            static const int kWeak[5] = {2, 6, 10, 14, 15};
            int added = 0, first_cand = -1;
            for (int k = 0; k < 5; ++k) {
                const int st = kWeak[k];
                if (orig[st] != '.') continue;
                if (first_cand < 0) first_cand = st;
                if (added >= 3 || rng.range(100) >= 45) continue;
                out[st] = uint8_t(kBassChars[1 + rng.range(3)]);
                ++added;
            }
            if (added == 0 && first_cand >= 0) out[first_cand] = uint8_t(kBassChars[1 + rng.range(3)]);
        } else if (lane == 2) {
            int r0 = 3;
            for (int i = 0; i < 16; ++i) if (orig[i] >= '2' && orig[i] <= '4') { r0 = orig[i] - '0'; break; }
            const int st = rng.range(2) ? 4 : 12;
            const int nr = 2 + ((r0 - 2 + 1 + rng.range(2)) % 3);
            out[st] = uint8_t('0' + nr);
            if (st == 4) out[8] = uint8_t('0' + r0);
        } else {
            int added = 0, first_cand = -1;
            for (int st = 1; st < 16; ++st) {
                if (st % 4 == 0) continue;
                if (orig[st] != '.' && orig[st] != '0') continue;
                if (first_cand < 0) first_cand = st;
                if (added >= 3 || rng.range(100) >= 35) continue;
                out[st] = (rng.range(3) == 0) ? uint8_t('2') : uint8_t('4');
                ++added;
            }
            if (added == 0 && first_cand >= 0) out[first_cand] = '4';
        }
    } else if (vr.mode == 3) {
        // ---- fill: rhythmic/groove variation anchoring beat 1 with turnarounds & fills ----
        if (lane == 3) {
            if (rng.range(2) == 0 && (orig[6] == '.' || orig[6] == '0')) out[6] = rng.range(2) ? uint8_t('1') : uint8_t('4');
            const int pat = rng.range(4);
            if (pat == 0) {
                out[12] = '2'; out[13] = '.'; out[14] = '2'; out[15] = '6';
            } else if (pat == 1) {
                out[12] = '1'; out[13] = '2'; out[14] = '1'; out[15] = '2';
            } else if (pat == 2) {
                out[10] = '1'; out[12] = '2'; out[13] = '4'; out[14] = '3'; out[15] = '2';
            } else {
                out[12] = '.'; out[13] = '.'; out[14] = '1'; out[15] = '3';
            }
        } else if (lane == 1) {
            const int pat = rng.range(3);
            if (pat == 0) {
                for (int st = 1; st < 16; ++st) out[st] = '.';
                out[2] = 'o'; out[4] = 'r'; out[6] = 'o'; out[8] = 'r'; out[10] = 'o'; out[12] = 'f'; out[14] = 't';
            } else if (pat == 1) {
                for (int st = 1; st < 16; ++st) out[st] = '.';
                out[4] = 't'; out[8] = 'f'; out[12] = 'o'; out[14] = 'f';
            } else {
                out[10] = 'f'; out[11] = '.'; out[12] = 't'; out[13] = '.'; out[14] = 'o'; out[15] = 'f';
            }
        } else if (lane == 0) {
            int anchor = -1;
            for (int st = 0; st < 8; ++st) {
                const int d = vary_lead_deg(orig[st]);
                if (d >= 0) anchor = d;
            }
            if (anchor < 0) {
                for (int st = 8; st < 16; ++st) {
                    const int d = vary_lead_deg(orig[st]);
                    if (d >= 0) { anchor = d; break; }
                }
            }
            if (anchor < 0) anchor = vary_snap_chord(mode, c, c);
            const int dir = rng.range(2) ? 1 : -1;
            int d = anchor;
            d = vary_scale_step(mode, d, dir); out[10] = vary_deg_char(d); out[11] = '.';
            d = vary_snap_chord(mode, vary_scale_step(mode, d, dir), c); out[12] = vary_deg_char(d); out[13] = '.';
            d = vary_scale_step(mode, d, dir); out[14] = vary_deg_char(d);
            d = vary_snap_chord(mode, vary_scale_step(mode, d, dir), c); out[15] = vary_deg_char(d);
        } else {
            out[12] = rng.range(2) ? uint8_t('2') : uint8_t('-');
            out[13] = '.'; out[14] = '.'; out[15] = '.';
        }
    } else {
        // ---- drift: subtle probabilistic step-wise evolution per generation locked to scale/chord ----
        const uint32_t steps = (gen <= 32u) ? gen : (1u + ((gen - 1u) % 32u));
        for (uint32_t g = 1; g <= steps; ++g) {
            VaryRng drng(vary_mix_seed(seed, lane, g, bar));
            if (lane == 0) {
                int pos[16], deg[16], n = 0;
                for (int i = 0; i < 16; ++i) {
                    const int d = vary_lead_deg(out[i]);
                    if (d >= 0) { pos[n] = i; deg[n] = d; ++n; }
                }
                if (n > 0) {
                    const int count = (n > 3 && drng.range(2) == 0) ? 2 : 1;
                    for (int m = 0; m < count; ++m) {
                        const int idx = drng.range(n);
                        const int dir = drng.range(2) ? 1 : -1;
                        int nd = vary_scale_step(mode, deg[idx], dir);
                        if (pos[idx] % 4 == 0) {
                            nd = vary_snap_chord(mode, nd, c);
                            if (nd == deg[idx]) nd = vary_snap_chord(mode, vary_scale_step(mode, deg[idx], dir * 2), c);
                        }
                        deg[idx] = nd;
                        out[pos[idx]] = vary_deg_char(nd);
                    }
                    if (drng.range(4) == 0) {
                        const int st = 1 + drng.range(15);
                        if (st % 4 != 0) {
                            if (out[st] == '.') {
                                int prev = deg[0];
                                for (int i = 0; i < n; ++i) if (pos[i] < st) prev = deg[i];
                                out[st] = vary_deg_char(vary_scale_step(mode, prev, drng.range(2) ? 1 : -1));
                            } else if (vary_lead_deg(out[st]) >= 0 && n > 2) {
                                out[st] = '.';
                            }
                        }
                    }
                }
            } else if (lane == 1) {
                int pos[16], bi[16], n = 0;
                for (int i = 0; i < 16; ++i) {
                    const int b = vary_bass_idx(out[i]);
                    if (b >= 0) { pos[n] = i; bi[n] = b; ++n; }
                }
                if (n > 0) {
                    const int idx = (n > 1 && pos[0] == 0) ? (1 + drng.range(n - 1)) : drng.range(n);
                    const int dir = drng.range(2) ? 1 : 3;
                    out[pos[idx]] = uint8_t(kBassChars[(bi[idx] + dir) % 4]);
                }
            } else if (lane == 2) {
                int idx = 0;
                for (int i = 0; i < 16; ++i) if (out[i] >= '2' && out[i] <= '4') { idx = i; break; }
                const int cur = (out[idx] >= '2' && out[idx] <= '4') ? (out[idx] - '2') : 1;
                const int step = drng.range(2) ? 1 : 2;
                out[idx] = uint8_t('2' + ((cur + step) % 3));
            } else {
                const int st = 1 + drng.range(15);
                int v = vary_drum_bits(out[st]);
                if (st % 2 == 0) v ^= 4;
                else if ((v & 1) == 0) v ^= 2;
                else v ^= 4;
                out[st] = vary_drum_char(v);
            }
        }
    }
}

int eff_tps(const Music& m) {
    if (m.cue_active) return m.cue_tune.tps;
    if (m.tps_ovr > 0) return m.tps_ovr;
    return sec_view(m.t, m.cur_sec).tps;
}
int eff_mode(const Music& m, int base_mode) {
    return (m.mode_ovr >= 0) ? (m.mode_ovr & 7) : (base_mode & 7);
}
const VaryRule& eff_vary(const Music& m, const SecView& sv, int lane) {
    return m.vary_ovr_set[lane] ? m.vary_ovr[lane] : sv.vary[lane];
}
bool eff_has_vary(const Music& m, const SecView& sv) {
    for (int l = 0; l < 4; ++l)
        if (eff_vary(m, sv, l).every > 0) return true;
    return false;
}

void mu_reset_lead(Music& m) {   // plan_MUSIC_SLIDE 4.3: a new tune, a stop, a queued swap and the edges of a cue
    m.ls_f = 0;
    m.ls_tie = false;
    m.ls_slur = false;
}

void mu_reset_dyn(Music& m) {
    for (int l = 0; l < 4; ++l) {
        m.lane_vol[l] = 15;
        m.vary_ovr[l] = VaryRule{};
        m.vary_ovr_set[l] = false;
    }
    m.lane_vol[4] = 15;
    for (int l = 0; l < kFilterLanes; ++l) {
        m.fo_set[l] = false;
        m.fo[l] = FilterSpec{};
        m.cur[l] = FilterSpec{};
    }
    m.cur_mix = MixSpec{};
    m.mix_active = false;
    m.kick_trig = 0;
    m.tps_ovr = 0;
    m.key_shift = 0;
    m.mode_ovr = -1;
    m.cur_sec = 0;
    m.pending_sec = -1;
    m.manual_sec = false;
    m.order_idx = 0;
    m.sec_bars_done = 0;
    m.has_queued = false;
    m.cue_active = false;
    m.cue_pending = false;
    m.cue_had_main = false;
    m.cue_done = false;
    m.cue_s = 0;
    m.cue_k = 0;
    m.cue_ar = 0;
    mu_reset_lead(m);
}

void mu_refresh_vary(Music& m, const SecView& sv, int b, uint32_t bar_idx) {
    const int md = eff_mode(m, sv.mode);
    const bool arp_was_active = m.vary_active[2];
    m.vary_bar = bar_idx;
    m.vary_b = b;
    for (int lane = 0; lane < 4; ++lane) {
        const VaryRule& vr = eff_vary(m, sv, lane);
        const uint32_t gen = vary_gen(vr, bar_idx);
        if (gen > 0 && sv.len[lane] > 0) {
            vary_generate_bar_sec(sv, md, vr, lane, b, gen, m.vary_buf[lane]);
            if (lane == 0) vary_fix_slurs(m.vary_buf[0]);
            m.vary_active[lane] = true;
        } else {
            m.vary_active[lane] = false;
        }
    }
    // If arp returned cleanly from variation to a written bar starting with '.', restore the written arp rate.
    if (arp_was_active && !m.vary_active[2] && sv.len[2] > 0 && sv_at(sv, 2, b * 17) == '.') {
        const int total = sv.bars * 16;
        int restored = 0;
        for (int back = 1; back <= total; ++back) {
            const int ps = ((b * 16 - back) % total + total) % total;
            const int ch = sv_at(sv, 2, ps + ps / 16);
            if (ch == '-') { restored = 0; break; }
            if (ch >= '2' && ch <= '4') { restored = ch - '0'; break; }
        }
        m.ar = restored;
    }
}

int active_at(const Music& m, const SecView& sv, int lane, int i, int st, bool hv) {
    if (hv && m.vary_active[lane]) return m.vary_buf[lane][st];
    return sv_at(sv, lane, i);
}
int active_run(const Music& m, const SecView& sv, int lane, int i, int st, bool hv, int* last = nullptr) {
    if (hv && m.vary_active[lane]) {
        int r = 1, lb = m.vary_buf[lane][st];
        for (int j = st + 1; j < 16; ++j) {
            const int c = m.vary_buf[lane][j];
            if (c == '.' || c == '~') { ++r; lb = c; }
            else break;
        }
        if (last) *last = lb;
        return r;
    }
    return sv_run(sv, lane, i, last);
}

bool sec_same_content(const SecView& a, const SecView& b) {
    if (a.bars != b.bars || a.tps != b.tps || a.key != b.key || a.mode != b.mode || a.lw != b.lw ||
        a.lv != b.lv || a.glide != b.glide || a.has_vary != b.has_vary || a.bw != b.bw || a.bv != b.bv ||
        a.dw != b.dw || a.dv != b.dv || a.pw != b.pw || a.pv != b.pv || !(*a.mix == *b.mix)) return false;
    for (int l = 0; l < 3; ++l)
        if (!(a.flt[l] == b.flt[l])) return false;
    if (std::memcmp(a.chords, b.chords, size_t(a.bars)) != 0) return false;
    for (int l = 0; l < 5; ++l) {
        if (a.len[l] != b.len[l]) return false;
        if (a.len[l] > 0 && std::memcmp(a.row[l], b.row[l], size_t(a.len[l])) != 0) return false;
        if (l < 4 && (a.vary[l].every != b.vary[l].every || a.vary[l].for_bars != b.vary[l].for_bars ||
            a.vary[l].mode != b.vary[l].mode || a.vary[l].has_seed != b.vary[l].has_seed ||
            a.vary[l].seed != b.vary[l].seed)) return false;
    }
    return true;
}

bool tune_same_content(const Tune& a, const Tune& b) {
    if (!sec_same_content(sec_view(a, 0), sec_view(b, 0))) return false;
    if (a.alt_n != b.alt_n || a.order_n != b.order_n) return false;
    for (int k = 0; k < a.alt_n; ++k) {
        if (a.alt[k].name_len != b.alt[k].name_len ||
            std::memcmp(a.alt[k].name, b.alt[k].name, size_t(a.alt[k].name_len)) != 0) return false;
        if (!sec_same_content(sec_view(a, k + 1), sec_view(b, k + 1))) return false;
    }
    for (int k = 0; k < a.order_n; ++k)
        if (a.order[k].sec != b.order[k].sec || a.order[k].bars != b.order[k].bars) return false;
    return true;
}

// The filter and mix settings each lane has now: the sequenced section's line, with music_filter's cutoff and resonance on top when one is
// in force (so a section change brings its own type, envelope, drive and key tracking), or off when it turned the lane off.
void mu_refresh_filters(const SecView& sv) {
    Music& m = g_dev.mu;
    m.cur_mix = *sv.mix;
    m.mix_active = sv.mix->active();
    for (int l = 0; l < kFilterLanes; ++l) {
        m.cur[l] = sv.flt[l];
        if (!m.fo_set[l]) continue;
        if (m.fo[l].type == 0) { m.cur[l] = FilterSpec{}; continue; }
        if (m.cur[l].type == 0) { m.cur[l] = FilterSpec{}; m.cur[l].type = 1; }   // no line: a plain howl
        m.cur[l].cut = m.fo[l].cut;
        m.cur[l].res = m.fo[l].res;
    }
}

// One record: voice(w, v_lane * mv / 15) then tone(f0, f1, ms). Nothing at volume 0 or when the queue is full.
// dw, dv: the fallback sound of a filtered bass (kAudioDryShift); given only for the bass lane.
// mix_lane: 1 lead, 2 bass, 3 arp, 4 pad, 5 drums-kick, 6 drums-snare/hat (tagged ONLY when mix_active).
void mu_emit_lane(int lane, int w, int v, int f0, int f1, int ms, int dw = -1, int dv = 0, int mix_lane = 0) {
    Device& d = g_dev;
    const int lv = (lane >= 0 && lane < 5) ? d.mu.lane_vol[lane] : 15;
    const int v_lane = (lv == 15) ? v : (v * lv / 15);
    const int vv = v_lane * d.mu.mv / 15;
    if (vv <= 0 || d.aq_n >= kMusicQueue) return;
    int32_t* e = d.aq + d.aq_n * kAudioFields;
    e[0] = int32_t(clampi(w & kAudioWaveMask, 0, 4) | (w & kAudioFlagMask));
    if (d.mu.mix_active) {
        const int ml = mix_lane > 0 ? mix_lane : (lane >= 0 && lane <= 4 ? lane + 1 : 0);
        if (ml > 0 && ml <= 7) e[0] |= int32_t(ml << kAudioMixLaneShift);
    }
    if (lane >= 0 && lane < kFilterLanes && d.mu.cur[lane].type != 0) {
        e[0] |= int32_t((lane + 1) << kAudioLaneShift);
        if (dw >= 0 && dw <= 3 && (dw != (w & kAudioWaveMask) || dv != v)) {   // the fallback, volume scaled as the record's own
            const int dv_lane = (lv == 15) ? dv : (dv * lv / 15);
            const int dvv = clampi(dv_lane * d.mu.mv / 15, 0, 15);
            e[0] |= int32_t(((dw + 1) << kAudioDryShift) | (dvv << kAudioDryVolShift));
        }
    }
    e[1] = int32_t(clampi(f0, 20, 20000));
    e[2] = int32_t(clampi(f1, 20, 20000));
    e[3] = int32_t(clampi(ms, 1, 2000));
    e[4] = int32_t(clampi(vv, 0, 15));
    ++d.aq_n;
}
int mu_ms(int r) { return int(clampi(int64_t(r) * eff_tps(g_dev.mu) * 50 / 3 - 20, 30, 2000)); }
void mu_pad(const SecView& sv, int ch, int run_r, int chord_deg) {
    if (sv.len[4] == 0) return;
    int d = -1;
    if (ch >= '0' && ch <= '6') d = ch - '0';
    else if (ch == 'c') d = chord_deg;
    if (d < 0) return;
    const Music& m = g_dev.mu;
    const int md = eff_mode(m, sv.mode);
    const int pm = (sv.key >= 6 ? 48 + sv.key : 60 + sv.key) + m.key_shift - 12;   // octave 3-4: keeps sub-200 Hz clean for bass
    const int ms = mu_ms(run_r);
    const int w = sv.pw | kAudioPad;
    mu_emit_lane(4, w, sv.pv, mhz(pm + mdeg(md, d)),     mhz(pm + mdeg(md, d)),     ms, -1, 0, 4);
    mu_emit_lane(4, w, sv.pv, mhz(pm + mdeg(md, d + 2)), mhz(pm + mdeg(md, d + 2)), ms, -1, 0, 4);
    mu_emit_lane(4, w, sv.pv, mhz(pm + mdeg(md, d + 4)), mhz(pm + mdeg(md, d + 4)), ms, -1, 0, 4);
}
// The one lead emitter of every path (plan_MUSIC_SLIDE 4.2). `ch` is this step's lead byte; the run of the note that
// starts here is `run_r` steps ending in `run_last`. A '~' as the last step of a note slurs it into the next degree: the
// departing record carries HOLD, the arriving one SLIDE with f0 = the previous pitch and the glide in ms.
void mu_lead(const SecView& sv, int ch, int run_r, int run_last) {
    Music& m = g_dev.mu;
    int dg = -1;
    if (ch >= '0' && ch <= '9') dg = ch - '0';
    if (ch >= 'a' && ch <= 'e') dg = ch - 'a' + 10;
    if (dg >= 0) {
        const int md = eff_mode(m, sv.mode);
        const int tm = (sv.key >= 6 ? 48 + sv.key : 60 + sv.key) + m.key_shift;
        const int f = mhz(tm + mdeg(md, dg));
        const int ms = mu_ms(run_r);
        const bool hold = run_r >= 2 && run_last == '~' && int64_t(run_r) * eff_tps(m) * 50 / 3 - 20 <= 2000;
        const bool sl = m.ls_slur && m.ls_tie && m.ls_f > 0;
        const int g = sl ? int(std::min(sv.glide, ms)) : 0;
        const int w = sv.lw | (hold ? kAudioHold : 0) | (sl ? kAudioSlide : 0) | (g << kAudioGlideShift);
        mu_emit_lane(0, w, sv.lv, sl ? m.ls_f : f, f, ms);
        m.ls_f = f;
        m.ls_tie = hold;
    } else if (ch == '-') {
        m.ls_tie = false;
    }
    m.ls_slur = (ch == '~');
}
void mu_arp(int j) {
    Music& m = g_dev.mu;
    const int f = (j % 3 == 1) ? m.a1 : (j % 3 == 2) ? m.a2 : m.a0;
    int ms = m.ar * 50 / 3 - 20;
    if (ms < 10) ms = 10;
    mu_emit_lane(2, 1, 4, f, f, ms);
}
void mu_cue_arp(int j) {
    Music& m = g_dev.mu;
    const int f = (j % 3 == 1) ? m.cue_a1 : (j % 3 == 2) ? m.cue_a2 : m.cue_a0;
    int ms = m.cue_ar * 50 / 3 - 20;
    if (ms < 10) ms = 10;
    mu_emit_lane(2, 1, 4, f, f, ms);
}
void mu_cue_step() {
    Music& m = g_dev.mu;
    const SecView sv = sec_view(m.cue_tune, 0);
    mu_refresh_filters(sv);
    const int nb = sv.bars;
    int s = m.cue_s;
    if (s >= nb * 16) s = 0;
    if (s + 1 >= nb * 16) m.cue_done = true;
    m.cue_s = (s + 1) % (nb * 16);
    const int b = s / 16;
    const int st = s % 16;
    (void)st;
    const int i = s + b;
    const int c = int(clampi(sv.chords[b] - '0', 0, 6));
    const int md = eff_mode(m, sv.mode);
    const int tm = (sv.key >= 6 ? 48 + sv.key : 60 + sv.key) + m.key_shift;
    const int bm = 36 + sv.key + m.key_shift;
    {
        const int ch = sv_at(sv, 0, i);
        int rl = ch;
        const int rr = sv_run(sv, 0, i, &rl);
        mu_lead(sv, ch, rr, rl);
    }
    const int bs = sv_at(sv, 1, i);
    const int off = bs == 'r' ? 0 : bs == 't' ? 2 : bs == 'f' ? 4 : bs == 'o' ? 7 : -1;
    if (off >= 0) {
        const int f = mhz(bm + mdeg(md, c + off));
        mu_emit_lane(1, sv.bw, sv.bv, f, f, mu_ms(sv_run(sv, 1, i)), sv.dw, sv.dv);
    }
    const int a = sv_at(sv, 2, i);
    if (a == '-') m.cue_ar = 0;
    if (a >= '2' && a <= '4') m.cue_ar = a - '0';
    if (m.cue_ar > 0) {
        m.cue_a0 = mhz(tm + mdeg(md, c));
        m.cue_a1 = mhz(tm + mdeg(md, c + 2));
        m.cue_a2 = mhz(tm + mdeg(md, c + 4));
        if (m.q == 0) mu_cue_arp(0);
    }
    if (m.q == 0) {
        const int dr = sv_at(sv, 3, i) - '0';
        if (dr > 0 && dr < 8) {
            if (dr & 1) {
                if (m.mix_active) {
                    m.kick_trig = (m.kick_trig >= 8388608u) ? 1u : (m.kick_trig + 1u);
                }
                mu_emit_lane(3, 2, 12, 140, 45, 80, -1, 0, 5);
            }
            if (dr & 2) mu_emit_lane(3, 4, 9, 1400, 500, 90, -1, 0, 6);
            if (dr & 4) mu_emit_lane(3, 4, 4, 9000, 9000, 25, -1, 0, 6);
        }
    }
    if (sv.len[4] > 0) {
        const int pch = sv_at(sv, 4, i);
        mu_pad(sv, pch, sv_run(sv, 4, i), c);
    }
}
// One step tick: bar-boundary transitions, then lead, bass, arpeggio note 0, kick, snare, hat.
void mu_step() {
    Music& m = g_dev.mu;
    if (m.s % 16 == 0) {
        if (m.cue_pending) {
            m.cue_pending = false;
            m.cue_active = true;
            m.cue_done = false;
            m.cue_s = 0;
            m.cue_ar = 0;
            mu_reset_lead(m);
            m.cue_k = 1 % m.cue_tune.tps;
            mu_cue_step();
            return;
        }
        if (m.has_queued) {
            m.t = m.queued_tune;
            m.has_queued = false;
            mu_reset_lead(m);
            m.cur_sec = (m.t.order_n > 0) ? int(m.t.order[0].sec) : 0;
            m.pending_sec = -1;
            m.manual_sec = false;
            m.order_idx = 0;
            m.sec_bars_done = 0;
            m.s = 0;
            m.ar = 0;
            m.bar_count = 0;
            m.vary_bar = ~0u;
            m.vary_b = -1;
            for (int l = 0; l < 4; ++l) m.vary_active[l] = false;
        } else if (m.pending_sec >= 0) {
            m.cur_sec = (m.pending_sec <= m.t.alt_n) ? m.pending_sec : 0;
            m.pending_sec = -1;
            m.s = 0;
            m.ar = 0;
            m.sec_bars_done = 0;
            m.vary_bar = ~0u;
            m.vary_b = -1;
        } else if (!m.manual_sec && m.t.order_n > 0 && m.last >= 0) {
            const OrderEntry& oe = m.t.order[m.order_idx];
            const int tgt = (oe.bars > 0) ? int(oe.bars) : sec_view(m.t, m.cur_sec).bars;
            if (m.sec_bars_done >= tgt) {
                m.order_idx = (m.order_idx + 1) % m.t.order_n;
                m.cur_sec = (m.t.order[m.order_idx].sec <= m.t.alt_n) ? int(m.t.order[m.order_idx].sec) : 0;
                m.sec_bars_done = 0;
                m.s = 0;
                m.ar = 0;
                m.vary_bar = ~0u;
                m.vary_b = -1;
            }
        }
    }
    const SecView sv = sec_view(m.t, m.cur_sec);
    mu_refresh_filters(sv);
    const int nb = sv.bars;
    int s = m.s;
    if (s >= nb * 16) s = 0;
    m.s = (s + 1) % (nb * 16);
    m.last = s;
    const int b = s / 16;
    const int st = s % 16;
    const uint32_t bar_idx = m.bar_count;
    if (st == 15) {
        ++m.bar_count;
        ++m.sec_bars_done;
    }
    const bool hv = eff_has_vary(m, sv);
    if (hv && (m.vary_bar != bar_idx || m.vary_b != b)) mu_refresh_vary(m, sv, b, bar_idx);
    const int i = s + b;
    const int c = int(clampi(sv.chords[b] - '0', 0, 6));
    const int md = eff_mode(m, sv.mode);
    const int tm = (sv.key >= 6 ? 48 + sv.key : 60 + sv.key) + m.key_shift;
    const int bm = 36 + sv.key + m.key_shift;
    {
        const int ch = active_at(m, sv, 0, i, st, hv);
        int rl = ch;
        const int rr = active_run(m, sv, 0, i, st, hv, &rl);
        mu_lead(sv, ch, rr, rl);
    }
    const int bs = active_at(m, sv, 1, i, st, hv);
    const int off = bs == 'r' ? 0 : bs == 't' ? 2 : bs == 'f' ? 4 : bs == 'o' ? 7 : -1;
    if (off >= 0) {
        const int f = mhz(bm + mdeg(md, c + off));
        mu_emit_lane(1, sv.bw, sv.bv, f, f, mu_ms(active_run(m, sv, 1, i, st, hv)), sv.dw, sv.dv);
    }
    const int a = active_at(m, sv, 2, i, st, hv);
    if (a == '-') m.ar = 0;
    if (a >= '2' && a <= '4') m.ar = a - '0';
    if (m.ar > 0) {
        m.a0 = mhz(tm + mdeg(md, c));
        m.a1 = mhz(tm + mdeg(md, c + 2));
        m.a2 = mhz(tm + mdeg(md, c + 4));
        if (m.q == 0) mu_arp(0);
    }
    if (m.q == 0) {
        const int dr = active_at(m, sv, 3, i, st, hv) - '0';
        if (dr > 0 && dr < 8) {
            if (dr & 1) {
                if (m.mix_active) {
                    m.kick_trig = (m.kick_trig >= 8388608u) ? 1u : (m.kick_trig + 1u);
                }
                mu_emit_lane(3, 2, 12, 140, 45, 80, -1, 0, 5);
            }
            if (dr & 2) mu_emit_lane(3, 4, 9, 1400, 500, 90, -1, 0, 6);
            if (dr & 4) mu_emit_lane(3, 4, 4, 9000, 9000, 25, -1, 0, 6);
        }
    }
    if (sv.len[4] > 0) {
        const int pch = sv_at(sv, 4, i);
        mu_pad(sv, pch, sv_run(sv, 4, i), c);
    }
}

// ---- the tune text parser: no logging; on a reject it returns false with the one line of 2.3 in `err` ----
const char* const kKeyNames[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
const char* const kModeNames[8] = {"major", "dorian", "phrygian", "lydian", "mixolydian", "minor", "pentatonic",
                                   "minor_pentatonic"};
const char* const kWaveNames[4] = {"square", "pulse", "triangle", "saw"};
const char* const kFilterNames[8] = {"howl", "howl_hp", "howl_late", "cascade", "cascade12", "prism", "prism_bp", "squelch"};
const char* const kGlueNames[4] = {"off", "gentle", "warm", "punch"};
const char* const kSendLaneNames[5] = {"lead", "bass", "arp", "pad", "drums"};
const char* const kLaneNames[6] = {"lead", "bass", "arp", "drums", "pad", "chords"};
const char* const kVaryModeNames[5] = {"scramble", "motif", "ornament", "fill", "drift"};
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

bool is_lower_name(const Tok& t, int max_len) {
    if (t.n < 1 || t.n > max_len || !(t.p[0] >= 'a' && t.p[0] <= 'z')) return false;
    for (int i = 0; i < t.n; ++i) {
        const int c = t.p[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) return false;
    }
    return true;
}

int tok_num5(const Tok& t) {   // a plain decimal of 1 to 5 digits, or -1 (the filter's cut goes to 20000)
    if (t.n < 1 || t.n > 5) return -1;
    int v = 0;
    for (int i = 0; i < t.n; ++i) {
        if (t.p[i] < '0' || t.p[i] > '9') return -1;
        v = v * 10 + (t.p[i] - '0');
    }
    return v;
}

bool parse_head_opts(const Tok tk[16], int nt, int from, const char* kind, int& tps, int& key, int& mode, int& lw,
                     int& lv, int& glide, int& bw, int& bv, int& pw, int& pv, std::string& err_out) {
    for (int k = from; k < nt;) {
        if (k + 1 >= nt) {
            err_out = std::string("a ") + kind + " word needs a value";
            return false;
        }
        if (tok_is(tk[k], "tps")) {
            const int v = tok_num(tk[k + 1]);
            if (v < 2 || v > 30) {
                err_out = "tps must be 2..30 (ticks per step; 10 = 90 bpm)";
                return false;
            }
            tps = v;
            k += 2;
        } else if (tok_is(tk[k], "key")) {
            const int v = tok_pick(tk[k + 1], kKeyNames, 12);
            if (v < 0) {
                err_out = "key must be C C# D D# E F F# G G# A A# B (or 0..11)";
                return false;
            }
            key = v;
            k += 2;
        } else if (tok_is(tk[k], "mode")) {
            const int v = tok_pick(tk[k + 1], kModeNames, 8);
            if (v < 0) {
                err_out =
                    "mode must be major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic (or 0..7)";
                return false;
            }
            mode = v;
            k += 2;
        } else if (tok_is(tk[k], "lead")) {
            const int v = tok_pick(tk[k + 1], kWaveNames, 4);
            const int vol = k + 2 < nt ? tok_num(tk[k + 2]) : -1;
            if (v < 0 || vol < 1 || vol > 15) {
                err_out = "lead needs a wave (square pulse triangle saw) and a volume 1..15";
                return false;
            }
            lw = v;
            lv = vol;
            k += 3;
        } else if (tok_is(tk[k], "bass")) {
            const int v = tok_pick(tk[k + 1], kWaveNames, 4);
            int vol = 10, used = 2;
            if (k + 2 < nt && tok_num(tk[k + 2]) >= 0) {
                vol = tok_num(tk[k + 2]);
                used = 3;
            }
            if (v < 0 || vol < 1 || vol > 15) {
                err_out = "bass needs a wave (square pulse triangle saw) and optionally a volume 1..15";
                return false;
            }
            bw = v;
            bv = vol;
            k += used;
        } else if (tok_is(tk[k], "pad")) {
            const int v = tok_pick(tk[k + 1], kWaveNames, 4);
            int vol = 6, used = 2;
            if (k + 2 < nt && tok_num(tk[k + 2]) >= 0) {
                vol = tok_num(tk[k + 2]);
                used = 3;
            }
            if (v < 0 || vol < 1 || vol > 15) {
                err_out = "pad needs a wave (square pulse triangle saw) and optionally a volume 1..15";
                return false;
            }
            pw = v;
            pv = vol;
            k += used;
        } else if (tok_is(tk[k], "glide")) {
            const int v = tok_num(tk[k + 1]);
            if (v < 0 || v > 1000) {
                err_out = "glide must be 0..1000 (milliseconds a slide takes)";
                return false;
            }
            glide = v;
            k += 2;
        } else {
            err_out = std::string("unknown ") + kind + " word (use tps, key, mode, lead, bass, glide)";
            return false;
        }
    }
    return true;
}

bool validate_sec_rows(const char* prefix, int bars, const uint8_t row[5][kTuneRow], const int len[5],
                       const bool seen[6], std::string& err_out) {
    static const char* const kSet[5] = {"0123456789abcde.~-", "rtfo.-", "234.-", "01234567.", "0123456c.-"};
    static const char* const kHelp[5] = {"is not a degree (use 0-9, a-e, ., ~ or -)",
                                         "is not a bass note (use r, t, f, o, . or -)",
                                         "is not an arpeggio code (use 2, 3, 4, . or -)",
                                         "is not a drum code (use 1-7, . or 0)",
                                         "is not a pad chord (use 0-6, c, . or -)"};
    const int need = bars * 17 - 1;
    for (int lane = 0; lane < 5; ++lane) {
        if (!seen[lane]) continue;
        const std::string lname = std::string(prefix) + kLaneNames[lane];
        if (len[lane] != need) {
            err_out = lname + ": the row has " + std::to_string(len[lane]) + " characters, need " +
                      std::to_string(need) + " for " + std::to_string(bars) + (bars == 1 ? " bar" : " bars");
            return false;
        }
        for (int k = 0; k < len[lane]; ++k) {
            const int c = row[lane][k];
            if (k % 17 == 16) {
                if (c != '|') {
                    err_out = lname + ", bar " + std::to_string(k / 17 + 1) + ": expected '|' between bars";
                    return false;
                }
                continue;
            }
            if (c >= 32 && c < 127 && std::strchr(kSet[lane], c)) continue;
            err_out = lname + ", bar " + std::to_string(k / 17 + 1) + " step " + std::to_string(k % 17 + 1) + ": " +
                      byte_echo(c) + " " + kHelp[lane];
            return false;
        }
        if (lane != 0) continue;
        // plan_MUSIC_SLIDE 3.1: V1 a '~' follows a note and at most 14 holds of it, V2 it comes right before a note
        auto is_deg = [](int c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'e'); };
        for (int k = 0; k < len[lane]; ++k) {
            if (row[lane][k] != '~') continue;
            const std::string at = lname + ", bar " + std::to_string(k / 17 + 1) + " step " + std::to_string(k % 17 + 1) + ": ";
            bool v1 = false;
            int dist = 1;
            for (int j = k - 1; j >= 0 && dist <= 15; --j) {
                const int c = row[lane][j];
                if (c == '|') continue;
                if (is_deg(c)) { v1 = true; break; }
                if (c != '.') break;
                ++dist;
            }
            if (!v1) {
                err_out = at + "'~' must follow a note or its holds (it slurs that note into the next)";
                return false;
            }
            int j = k + 1;
            while (j < len[lane] && row[lane][j] == '|') ++j;
            if (j >= len[lane]) j = 0;
            if (!is_deg(row[lane][j])) {
                err_out = at + "'~' must come right before a note (the note it slides into)";
                return false;
            }
        }
    }
    return true;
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
    bool head = false;
    bool seen[6] = {false, false, false, false, false, false}, seen_vary[4] = {false, false, false, false};
    bool alt_seen[kMaxAltSections][6] = {};
    bool alt_seen_vary[kMaxAltSections][4] = {};
    int cur_sec_idx = -1;   // -1 = main tune; 0..kMaxAltSections-1 = alt section
    bool seen_flt[3] = {false, false, false};
    bool alt_seen_flt[kMaxAltSections][3] = {};
    bool seen_dry = false, alt_seen_dry[kMaxAltSections] = {};
    bool seen_rev = false, alt_seen_rev[kMaxAltSections] = {};
    bool seen_send[5] = {}, alt_seen_send[kMaxAltSections][5] = {};
    bool seen_glue = false, alt_seen_glue[kMaxAltSections] = {};
    bool seen_duck = false, alt_seen_duck[kMaxAltSections] = {};
    bool seen_order = false;
    int order_line = 0, order_n = 0;
    char order_names[kMaxTuneOrder][17] = {};
    int order_name_len[kMaxTuneOrder] = {};
    uint8_t order_bars[kMaxTuneOrder] = {};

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
            if (nt < 2 || !is_lower_name(tk[1], 24)) return fail(line, kNameMsg);
            std::memcpy(t.name, tk[1].p, size_t(tk[1].n));
            t.name_len = tk[1].n;
            if (!parse_head_opts(tk, nt, 2, "header", t.tps, t.key, t.mode, t.lw, t.lv, t.glide, t.bw, t.bv, t.pw, t.pv, w)) return fail(line, w.c_str());
            head = true;
            continue;
        }
        if (tok_is(tk[0], "section")) {
            static const char* const kSecNameMsg =
                "section name must be a lowercase letter then up to 15 letters, digits or _";
            if (nt < 2 || !is_lower_name(tk[1], 16)) return fail(line, kSecNameMsg);
            if (tok_is(tk[1], "main")) return fail(line, "section name 'main' is reserved");
            for (int a = 0; a < t.alt_n; ++a) {
                if (t.alt[a].name_len == tk[1].n && std::memcmp(t.alt[a].name, tk[1].p, size_t(tk[1].n)) == 0)
                    return fail(line, (std::string("section ") + std::string(t.alt[a].name, size_t(t.alt[a].name_len)) +
                                       " is given twice")
                                          .c_str());
            }
            if (t.alt_n >= kMaxAltSections) return fail(line, "too many sections (max 4)");
            TuneSection& sc = t.alt[t.alt_n];
            sc = TuneSection{};
            std::memcpy(sc.name, tk[1].p, size_t(tk[1].n));
            sc.name_len = tk[1].n;
            sc.tps = t.tps;
            sc.key = t.key;
            sc.mode = t.mode;
            sc.lw = t.lw;
            sc.lv = t.lv;
            sc.glide = t.glide;
            sc.bw = t.bw;
            sc.bv = t.bv;
            sc.dw = t.dw;
            sc.dv = t.dv;
            sc.pw = t.pw;
            sc.pv = t.pv;
            sc.mix = t.mix;
            for (int l = 0; l < 3; ++l) sc.flt[l] = t.flt[l];
            if (!parse_head_opts(tk, nt, 2, "section", sc.tps, sc.key, sc.mode, sc.lw, sc.lv, sc.glide, sc.bw, sc.bv, sc.pw, sc.pv, w))
                return fail(line, w.c_str());
            cur_sec_idx = t.alt_n;
            ++t.alt_n;
            continue;
        }
        if (tok_is(tk[0], "order")) {
            if (seen_order) return fail(line, "order is given twice");
            if (nt < 2) return fail(line, "order needs at least one section name");
            seen_order = true;
            order_line = line;
            for (int k = 1; k < nt; ++k) {
                if (order_n >= kMaxTuneOrder) return fail(line, "order has too many entries");
                const Tok& et = tk[k];
                int colon = -1;
                for (int q = 0; q < et.n; ++q) {
                    if (et.p[q] == ':') { colon = q; break; }
                }
                const Tok nm_tok{et.p, colon >= 0 ? colon : et.n};
                if (!is_lower_name(nm_tok, 16)) return fail(line, "order: invalid section name");
                int ob = 0;
                if (colon >= 0) {
                    const Tok br_tok{et.p + colon + 1, et.n - colon - 1};
                    ob = tok_num(br_tok);
                    if (ob < 1 || ob > 64) return fail(line, "order bars must be 1..64");
                }
                std::memcpy(order_names[order_n], nm_tok.p, size_t(nm_tok.n));
                order_name_len[order_n] = nm_tok.n;
                order_bars[order_n] = uint8_t(ob);
                ++order_n;
            }
            continue;
        }
        bool* cur_seen = (cur_sec_idx < 0) ? seen : alt_seen[cur_sec_idx];
        bool* cur_seen_vary = (cur_sec_idx < 0) ? seen_vary : alt_seen_vary[cur_sec_idx];
        VaryRule* cur_vary = (cur_sec_idx < 0) ? t.vary : t.alt[cur_sec_idx].vary;
        bool& cur_has_vary = (cur_sec_idx < 0) ? t.has_vary : t.alt[cur_sec_idx].has_vary;
        uint8_t (*cur_row)[kTuneRow] = (cur_sec_idx < 0) ? t.row : t.alt[cur_sec_idx].row;
        int* cur_len = (cur_sec_idx < 0) ? t.len : t.alt[cur_sec_idx].len;
        uint8_t* cur_chords = (cur_sec_idx < 0) ? t.chords : t.alt[cur_sec_idx].chords;
        int& cur_bars = (cur_sec_idx < 0) ? t.bars : t.alt[cur_sec_idx].bars;

        if (tok_is(tk[0], "filter")) {
            // filter <lead|bass|arp> <type|off> [cut 20..20000] [res 0..15] [env 0..15] [dec 1..5000] [drive 0..15] [key 0..15]
            int fl = -1;
            for (int k = 0; k < 3; ++k)
                if (nt >= 2 && tok_is(tk[1], kLaneNames[k])) fl = k;
            if (fl < 0) return fail(line, "filter lane must be lead, bass or arp (drums take no filter)");
            bool& fseen = (cur_sec_idx < 0) ? seen_flt[fl] : alt_seen_flt[cur_sec_idx][fl];
            if (fseen) return fail(line, (std::string("filter ") + kLaneNames[fl] + " is given twice").c_str());
            if (nt < 3) return fail(line, "filter needs a type: howl howl_hp howl_late cascade cascade12 prism prism_bp squelch or off");
            FilterSpec fs;
            if (tok_is(tk[2], "off")) {
                fs.type = 0;
            } else {
                int ty = -1;
                for (int k = 0; k < 8; ++k)
                    if (tok_is(tk[2], kFilterNames[k])) ty = k;
                if (ty < 0) return fail(line, "filter type must be howl howl_hp howl_late cascade cascade12 prism prism_bp squelch or off");
                fs.type = uint8_t(ty + 1);
            }
            for (int k = 3; k < nt;) {
                if (k + 1 >= nt) return fail(line, "a filter word needs a value");
                const int v = tok_num5(tk[k + 1]);
                if (tok_is(tk[k], "cut")) {
                    if (v < 20 || v > 20000) return fail(line, "filter cut must be 20..20000 (Hz)");
                    fs.cut = uint16_t(v);
                } else if (tok_is(tk[k], "res")) {
                    if (v < 0 || v > 15) return fail(line, "filter res must be 0..15");
                    fs.res = uint8_t(v);
                } else if (tok_is(tk[k], "env")) {
                    if (v < 0 || v > 15) return fail(line, "filter env must be 0..15 (0 to 6 octaves above cut)");
                    fs.env = uint8_t(v);
                } else if (tok_is(tk[k], "dec")) {
                    if (v < 1 || v > 5000) return fail(line, "filter dec must be 1..5000 (ms)");
                    fs.dec = uint16_t(v);
                } else if (tok_is(tk[k], "drive")) {
                    if (v < 0 || v > 15) return fail(line, "filter drive must be 0..15");
                    fs.drive = uint8_t(v);
                } else if (tok_is(tk[k], "key")) {
                    if (v < 0 || v > 15) return fail(line, "filter key must be 0..15 (key tracking, 0 to 100%)");
                    fs.key = uint8_t(v);
                } else {
                    return fail(line, "unknown filter word (use cut, res, env, dec, drive, key)");
                }
                k += 2;
            }
            fseen = true;
            ((cur_sec_idx < 0) ? t.flt : t.alt[cur_sec_idx].flt)[fl] = fs;
            continue;
        }
        if (tok_is(tk[0], "fallback")) {
            // fallback <wave> [vol]: the bass while its filter is not running (default triangle 10, the bass before filters existed)
            const int v = nt >= 2 ? tok_pick(tk[1], kWaveNames, 4) : -1;
            const int vol = nt >= 3 ? tok_num(tk[2]) : 10;
            if (v < 0 || nt > 3 || vol < 1 || vol > 15) return fail(line, "fallback needs a wave (square pulse triangle saw) and optionally a volume 1..15");
            bool& dseen = (cur_sec_idx < 0) ? seen_dry : alt_seen_dry[cur_sec_idx];
            if (dseen) return fail(line, "fallback is given twice");
            dseen = true;
            if (cur_sec_idx < 0) { t.dw = v; t.dv = vol; } else { t.alt[cur_sec_idx].dw = v; t.alt[cur_sec_idx].dv = vol; }
            continue;
        }
        if (tok_is(tk[0], "vary")) {
            if (nt < 2) return fail(line, "vary lane must be lead, bass, arp or drums");
            int vl = -1;
            for (int k = 0; k < 4; ++k)
                if (tok_is(tk[1], kLaneNames[k])) vl = k;
            if (vl < 0) return fail(line, "vary lane must be lead, bass, arp or drums");
            if (cur_seen_vary[vl]) return fail(line, (std::string("vary ") + kLaneNames[vl] + " is given twice").c_str());
            VaryRule vr;
            bool has_every = false;
            for (int k = 2; k < nt;) {
                if (k + 1 >= nt) return fail(line, "a vary word needs a value");
                if (tok_is(tk[k], "every")) {
                    const int v = tok_num(tk[k + 1]);
                    if (v < 1 || v > 64) return fail(line, "vary every must be 1..64");
                    vr.every = uint8_t(v);
                    has_every = true;
                    k += 2;
                } else if (tok_is(tk[k], "for")) {
                    const int v = tok_num(tk[k + 1]);
                    if (v < 0 || v > 64) return fail(line, "vary for must be 0..64");
                    vr.for_bars = uint8_t(v);
                    k += 2;
                } else if (tok_is(tk[k], "mode")) {
                    const int v = tok_pick(tk[k + 1], kVaryModeNames, 5);
                    if (v < 0) return fail(line, "vary mode must be scramble motif ornament fill drift (or 0..4)");
                    vr.mode = uint8_t(v);
                    k += 2;
                } else if (tok_is(tk[k], "seed")) {
                    const int v = tok_num(tk[k + 1]);
                    if (v < 0 || v > 9999) return fail(line, "vary seed must be 0..9999");
                    vr.seed = uint16_t(v);
                    vr.has_seed = 1;
                    k += 2;
                } else {
                    return fail(line, "unknown vary word (use every, for, mode, seed)");
                }
            }
            if (!has_every) return fail(line, "vary needs 'every <1..64>'");
            if (!vr.has_seed) vr.seed = vary_fnv_name(t.name, t.name_len);
            cur_seen_vary[vl] = true;
            cur_vary[vl] = vr;
            cur_has_vary = true;
            continue;
        }
        if (tok_is(tk[0], "reverb")) {
            // reverb <size 0..15> <damp 0..15> <mix 0..15>
            if (nt != 4) return fail(line, "reverb needs size, damp and mix (each 0..15)");
            const int sz = tok_num(tk[1]), dm = tok_num(tk[2]), mx = tok_num(tk[3]);
            if (sz < 0 || sz > 15 || dm < 0 || dm > 15 || mx < 0 || mx > 15)
                return fail(line, "reverb size, damp and mix must each be 0..15");
            bool& rseen = (cur_sec_idx < 0) ? seen_rev : alt_seen_rev[cur_sec_idx];
            if (rseen) return fail(line, "reverb is given twice");
            rseen = true;
            MixSpec& ms = (cur_sec_idx < 0) ? t.mix : t.alt[cur_sec_idx].mix;
            ms.has_reverb = true;
            ms.rev_size = uint8_t(sz);
            ms.rev_damp = uint8_t(dm);
            ms.rev_mix = uint8_t(mx);
            // Default sends when reverb is enabled and no explicit send line was given for that lane (in this section or inherited from the main tune).
            static const uint8_t kDefSend[5] = {5, 0, 4, 10, 2};   // lead, bass, arp, pad, drums
            bool* sseen = (cur_sec_idx < 0) ? seen_send : alt_seen_send[cur_sec_idx];
            for (int l = 0; l < 5; ++l)
                if (!sseen[l] && !(cur_sec_idx >= 0 && seen_send[l])) ms.send[l] = kDefSend[l];
            continue;
        }
        if (tok_is(tk[0], "send")) {
            // send <lead|bass|arp|pad|drums> <0..15>
            int sl = -1;
            for (int k = 0; k < 5; ++k)
                if (nt >= 2 && tok_is(tk[1], kSendLaneNames[k])) sl = k;
            if (sl < 0) return fail(line, "send lane must be lead, bass, arp, pad or drums");
            if (nt != 3) return fail(line, "send needs a lane and a level 0..15");
            const int v = tok_num(tk[2]);
            if (v < 0 || v > 15) return fail(line, "send level must be 0..15");
            bool& sseen = (cur_sec_idx < 0) ? seen_send[sl] : alt_seen_send[cur_sec_idx][sl];
            if (sseen) return fail(line, (std::string("send ") + kSendLaneNames[sl] + " is given twice").c_str());
            sseen = true;
            MixSpec& ms = (cur_sec_idx < 0) ? t.mix : t.alt[cur_sec_idx].mix;
            ms.send[sl] = uint8_t(v);
            continue;
        }
        if (tok_is(tk[0], "glue")) {
            // glue <off|gentle|warm|punch> [mix 0..15]
            const int gp = nt >= 2 ? tok_pick(tk[1], kGlueNames, 4) : -1;
            const int gm = nt >= 3 ? tok_num(tk[2]) : 15;
            if (gp < 0 || nt > 3 || gm < 0 || gm > 15)
                return fail(line, "glue needs off, gentle, warm or punch and optionally a mix 0..15");
            bool& gseen = (cur_sec_idx < 0) ? seen_glue : alt_seen_glue[cur_sec_idx];
            if (gseen) return fail(line, "glue is given twice");
            gseen = true;
            MixSpec& ms = (cur_sec_idx < 0) ? t.mix : t.alt[cur_sec_idx].mix;
            ms.glue_preset = uint8_t(gp);
            ms.glue_mix = uint8_t(gm);
            continue;
        }
        if (tok_is(tk[0], "duck")) {
            // duck <amount 0..15> [rel 20..500]
            const int amt = nt >= 2 ? tok_num(tk[1]) : -1;
            const int rel = nt >= 3 ? tok_num(tk[2]) : 140;
            if (amt < 0 || amt > 15 || nt > 3 || rel < 20 || rel > 500)
                return fail(line, "duck needs an amount 0..15 and optionally a release 20..500 ms");
            bool& dseen = (cur_sec_idx < 0) ? seen_duck : alt_seen_duck[cur_sec_idx];
            if (dseen) return fail(line, "duck is given twice");
            dseen = true;
            MixSpec& ms = (cur_sec_idx < 0) ? t.mix : t.alt[cur_sec_idx].mix;
            ms.duck_amt = uint8_t(amt);
            ms.duck_rel = uint16_t(rel);
            continue;
        }
        int lane = -1;
        for (int k = 0; k < 6; ++k)
            if (tok_is(tk[0], kLaneNames[k])) lane = k;
        if (lane < 0) return fail(line, "a line must start with lead, bass, arp, drums or chords");
        if (cur_seen[lane]) return fail(line, (std::string(kLaneNames[lane]) + " is given twice").c_str());
        if (nt != 2) return fail(line, (std::string(kLaneNames[lane]) + " needs one row with no spaces").c_str());
        cur_seen[lane] = true;
        const Tok& r = tk[1];
        if (lane == 5) {
            if (r.n < 1 || r.n > kMaxTuneBars) return fail(line, "chords needs 1 to 8 digits, one per bar");
            for (int k = 0; k < r.n; ++k) {
                if (r.p[k] < '0' || r.p[k] > '6') {
                    w = "chords: bar " + std::to_string(k + 1) + ": " + byte_echo(r.p[k]) + " is not a chord (use 0-6)";
                    return fail(line, w.c_str());
                }
                cur_chords[k] = r.p[k];
            }
            cur_bars = r.n;
            continue;
        }
        if (r.n > kTuneRow) return fail(line, (std::string(kLaneNames[lane]) + ": the row is longer than 8 bars").c_str());
        std::memcpy(cur_row[lane], r.p, size_t(r.n));
        cur_len[lane] = r.n;
    }
    if (!head) return fail_plain("empty tune");
    if (!seen[5]) return fail_plain("chords is missing (one digit 0-6 per bar)");
    if (!validate_sec_rows("", t.bars, t.row, t.len, seen, w)) return fail_plain(w);
    for (int a = 0; a < t.alt_n; ++a) {
        TuneSection& sc = t.alt[a];
        if (!alt_seen[a][5]) {
            sc.bars = t.bars;
            std::memcpy(sc.chords, t.chords, size_t(t.bars));
        }
        const std::string pfx = "section " + std::string(sc.name, size_t(sc.name_len)) + " ";
        if (!validate_sec_rows(pfx.c_str(), sc.bars, sc.row, sc.len, alt_seen[a], w)) return fail_plain(w);
        for (int l = 0; l < 5; ++l) {
            if (!alt_seen[a][l] && sc.bars == t.bars && seen[l]) {
                sc.len[l] = t.len[l];
                std::memcpy(sc.row[l], t.row[l], size_t(t.len[l]));
                if (l < 4 && !alt_seen_vary[a][l] && seen_vary[l]) sc.vary[l] = t.vary[l];
            }
            if (l < 4 && sc.vary[l].every > 0) sc.has_vary = true;
        }
    }
    if (seen_order) {
        for (int k = 0; k < order_n; ++k) {
            int sec_idx = -1;
            if (order_name_len[k] == 4 && std::memcmp(order_names[k], "main", 4) == 0) {
                sec_idx = 0;
            } else {
                for (int a = 0; a < t.alt_n; ++a) {
                    if (t.alt[a].name_len == order_name_len[k] &&
                        std::memcmp(t.alt[a].name, order_names[k], size_t(t.alt[a].name_len)) == 0) {
                        sec_idx = a + 1;
                        break;
                    }
                }
            }
            if (sec_idx < 0) {
                w = "order: unknown section '" + std::string(order_names[k], size_t(order_name_len[k])) + "'";
                return fail(order_line, w.c_str());
            }
            t.order[k] = OrderEntry{uint8_t(sec_idx), order_bars[k]};
        }
        t.order_n = order_n;
    }
    return true;
}

bool ring_has(const Music& m, uint32_t h, int64_t len) {
    for (int i = 0; i < m.ring_fill; ++i)
        if (m.ring_h[i] == h && m.ring_len[i] == len) return true;
    return false;
}

void log_bad_tune(Music& m, const uint8_t* p, int64_t len, const std::string& err) {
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
}

// ---- natives 42-47, 56-62 ----
int64_t n_music(uint8_t* p, int64_t len) {
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    Music& m = g_dev.mu;
    Tune t;
    std::string err;
    if (!parse_tune(p, len, t, err)) {
        log_bad_tune(m, p, len, err);
        return 0;   // whatever was playing plays on, unchanged
    }
    const bool same = m.on && t.name_len == m.t.name_len && std::memcmp(t.name, m.t.name, size_t(t.name_len)) == 0;
    const bool keep_vary = same && tune_same_content(m.t, t);
    m.t = t;
    if (!same) {
        mu_reset_dyn(m);
        m.s = 0;
        m.k = 0;
        m.ar = 0;
        m.last = -1;
        m.paused = false;
        m.bar_count = 0;
        m.vary_bar = ~0u;
        m.vary_b = -1;
        for (int l = 0; l < 4; ++l) m.vary_active[l] = false;
        if (m.t.order_n > 0) m.cur_sec = int(m.t.order[0].sec);
    } else if (!keep_vary) {
        m.vary_bar = ~0u;
        m.vary_b = -1;
        if (m.cur_sec > m.t.alt_n) m.cur_sec = 0;
        if (m.order_idx >= m.t.order_n) {
            m.order_idx = 0;
            m.sec_bars_done = 0;
        }
    }
    m.on = true;
    return 1;
}
void n_music_stop() {
    Music& m = g_dev.mu;
    mu_reset_dyn(m);
    m.on = false;
    m.paused = false;
    m.last = -1;
    m.q = 0;
    m.bar_count = 0;
    m.vary_bar = ~0u;
    m.vary_b = -1;
    for (int l = 0; l < 4; ++l) m.vary_active[l] = false;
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

void n_music_lane(int64_t lane, int64_t vol) {
    Music& m = g_dev.mu;
    const int vv = (vol < 0) ? 15 : int(clampi(vol, 0, 15));
    if (lane == -1) {
        for (int l = 0; l < 5; ++l) m.lane_vol[l] = vv;
    } else if (lane >= 0 && lane < 5) {
        m.lane_vol[lane] = vv;
    }
}
// music_filter(lane, cut, res): game-driven filter on lane 0..2 (lead, bass, arp). cut 20..20000 Hz and res 0..15 set the
// cutoff and resonance of the lane's filter (the tune's own type, envelope, drive and key tracking stay; a tune without a
// filter on the lane gets a plain howl) and stay in force across sections, each with its own type and envelope;
// (lane, 0, 0) turns the lane's filter off; a negative cut gives the lane back to the tune's own filter line. lane -1 is all three. Reset by a new tune, as music_lane is.
void n_music_filter(int64_t lane, int64_t cut, int64_t res) {
    Music& m = g_dev.mu;
    for (int l = 0; l < kFilterLanes; ++l) {
        if (lane != -1 && lane != l) continue;
        if (cut < 0) {
            m.fo_set[l] = false;
            m.fo[l] = FilterSpec{};
        } else if (cut == 0 && res == 0) {
            m.fo_set[l] = true;
            m.fo[l] = FilterSpec{};
        } else {
            m.fo_set[l] = true;
            m.fo[l] = FilterSpec{};
            m.fo[l].type = 1;   // on; mu_refresh_filters takes the type and the rest from the section's own line
            m.fo[l].cut = uint16_t(clampi(cut, 20, 20000));
            m.fo[l].res = uint8_t(clampi(res, 0, 15));
        }
    }
    if (m.on) mu_refresh_filters(sec_view(m.cue_active ? m.cue_tune : m.t, m.cue_active ? 0 : m.cur_sec));
}
void n_music_tempo(int64_t tps) {
    g_dev.mu.tps_ovr = (tps <= 0) ? 0 : int(clampi(tps, 2, 30));
}
void n_music_transpose(int64_t semi, int64_t mode) {
    Music& m = g_dev.mu;
    m.key_shift = int(clampi(semi, -24, 24));
    m.mode_ovr = (mode >= 0 && mode <= 7) ? int(mode) : -1;
    m.vary_bar = ~0u;
}
void n_music_vary(int64_t lane, int64_t every, int64_t for_bars, int64_t mode_seed) {
    if (lane < 0 || lane > 3) return;
    Music& m = g_dev.mu;
    if (every < 0) {
        m.vary_ovr_set[lane] = false;
        m.vary_ovr[lane] = VaryRule{};
    } else if (every == 0) {
        m.vary_ovr_set[lane] = true;
        m.vary_ovr[lane] = VaryRule{};
    } else {
        m.vary_ovr_set[lane] = true;
        VaryRule& vr = m.vary_ovr[lane];
        vr.every = uint8_t(clampi(every, 1, 64));
        vr.for_bars = uint8_t(clampi(for_bars, 0, 64));
        if (mode_seed >= 8) {
            vr.mode = uint8_t(clampi(mode_seed & 7, 0, 4));
            vr.seed = uint16_t(clampi((mode_seed >> 3) - 1, 0, 9999));
            vr.has_seed = 1;
        } else {
            vr.mode = uint8_t(clampi(mode_seed, 0, 4));
            vr.seed = vary_fnv_name(m.t.name, m.t.name_len);
            vr.has_seed = 0;
        }
    }
    m.vary_bar = ~0u;
}
int64_t n_music_section(uint8_t* p, int64_t len, int64_t quantized) {
    Music& m = g_dev.mu;
    if (!m.on) return 0;
    if (!p || len <= 0) {
        m.manual_sec = false;
        m.pending_sec = -1;
        return 1;
    }
    int target = -1;
    if (len == 4 && std::memcmp(p, "main", 4) == 0) {
        target = 0;
    } else {
        for (int a = 0; a < m.t.alt_n; ++a) {
            if (m.t.alt[a].name_len == len && std::memcmp(m.t.alt[a].name, p, size_t(len)) == 0) {
                target = a + 1;
                break;
            }
        }
    }
    if (target < 0) return 0;
    m.manual_sec = true;
    if (quantized != 0) {
        if (target == m.cur_sec) {
            m.pending_sec = -1;
        } else {
            m.pending_sec = target;
        }
        return 1;
    }
    m.pending_sec = -1;
    if (target != m.cur_sec) {
        m.cur_sec = target;
        const int nb = sec_view(m.t, target).bars;
        m.s = (nb > 0) ? (m.s % (nb * 16)) : 0;
        m.sec_bars_done = 0;
        m.vary_bar = ~0u;
        m.vary_b = -1;
    }
    return 1;
}
int64_t n_music_queue(uint8_t* p, int64_t len) {
    Music& m = g_dev.mu;
    if (!m.on) return n_music(p, len);
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    Tune qt;
    std::string err;
    if (!parse_tune(p, len, qt, err)) {
        log_bad_tune(m, p, len, err);
        return 0;
    }
    m.queued_tune = qt;
    m.has_queued = true;
    return 1;
}
int64_t n_music_cue(uint8_t* p, int64_t len, int64_t quantized) {
    Work wk;
    wk.extra = len > 0 ? (len >> 3) : 0;
    Music& m = g_dev.mu;
    Tune ct;
    std::string err;
    if (!parse_tune(p, len, ct, err)) {
        log_bad_tune(m, p, len, err);
        return 0;
    }
    m.cue_tune = ct;
    m.cue_had_main = m.on;
    if (!m.on || quantized == 0) {
        m.cue_pending = false;
        m.cue_active = true;
        m.cue_done = false;
        m.cue_s = 0;
        m.cue_k = 0;
        m.cue_ar = 0;
        mu_reset_lead(m);
        m.on = true;
        m.paused = false;
    } else {
        m.cue_pending = true;
    }
    return 1;
}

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

namespace {
void music_tick_body();
}
void device_music_tick() {
    music_tick_body();
    Device& d = g_dev;
    const Music& m = d.mu;
    for (int l = 0; l < kFilterLanes; ++l) {
        int32_t* row = d.fltab + l * kFilterFields;
        const FilterSpec& f = m.cur[l];
        const bool live = m.on && f.type != 0;
        row[0] = live ? f.type : 0;
        row[1] = live ? f.cut : 0;
        row[2] = live ? f.res : 0;
        row[3] = live ? f.env : 0;
        row[4] = live ? f.dec : 0;
        row[5] = live ? f.drive : 0;
        row[6] = live ? f.key : 0;
        row[7] = 0;
    }
    const bool mix_live = m.on && m.mix_active;
    std::memset(d.mixtab, 0, sizeof d.mixtab);
    if (mix_live) {
        const MixSpec& mx = m.cur_mix;
        const bool rev_on = mx.has_reverb && mx.rev_mix > 0;
        d.mixtab[0] = rev_on ? mx.rev_size : -1;
        d.mixtab[1] = rev_on ? mx.rev_damp : 0;
        d.mixtab[2] = rev_on ? mx.rev_mix : 0;
        if (rev_on) {
            for (int l = 0; l < 5; ++l) d.mixtab[3 + l] = mx.send[l];
        }
        d.mixtab[8] = mx.glue_preset;
        d.mixtab[9] = mx.glue_preset > 0 ? mx.glue_mix : 0;
        d.mixtab[10] = 0;
        d.mixtab[11] = mx.duck_amt;
        d.mixtab[12] = mx.duck_amt > 0 ? mx.duck_rel : 0;
        d.mixtab[13] = int32_t(m.kick_trig);
    }
}
namespace {
void music_tick_body() {
    Device& d = g_dev;
    d.aq_music = d.aq_n;
    Music& m = d.mu;
    if (!m.on || m.paused) return;
    if (m.cue_active && m.cue_done && m.cue_k == 0) {
        m.cue_active = false;
        m.cue_done = false;
        if (!m.cue_had_main) {
            n_music_stop();
            return;
        }
        m.k = 0;
        m.ar = 0;
        mu_reset_lead(m);
    }
    if (m.cue_active) {
        const int ctps = m.cue_tune.tps;
        if (m.q > 0) --m.q;
        const int kk = m.cue_k % ctps;
        m.cue_k = (kk + 1) % ctps;
        if (kk == 0) mu_cue_step();
        else if (m.cue_ar > 0 && m.q == 0 && kk % m.cue_ar == 0 && kk + m.cue_ar <= ctps) mu_cue_arp(kk / m.cue_ar);
        return;
    }
    const int tps = eff_tps(m);
    if (m.q > 0) --m.q;
    const int kk = m.k % tps;
    m.k = (kk + 1) % tps;
    if (kk == 0) mu_step();
    else if (m.ar > 0 && m.q == 0 && kk % m.ar == 0 && kk + m.ar <= tps) mu_arp(kk / m.ar);
}

}  // namespace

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

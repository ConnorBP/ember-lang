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

void vary_generate_bar(const Tune& t, int lane, int bar, uint32_t gen, uint8_t out[16]) {
    const int base = bar * 17;
    uint8_t orig[16];
    for (int i = 0; i < 16; ++i) {
        orig[i] = uint8_t(lane_at(t, lane, base + i));
        out[i] = orig[i];
    }
    if (t.len[lane] == 0 || gen == 0 || !vary_bar_has_events(lane, orig)) return;

    const VaryRule& vr = t.vary[lane];
    const int mode = t.mode & 7;
    const int c = int(clampi(t.chords[bar] - '0', 0, 6));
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

void mu_refresh_vary(Music& m, int b, uint32_t bar_idx) {
    const Tune& t = m.t;
    const bool arp_was_active = m.vary_active[2];
    m.vary_bar = bar_idx;
    m.vary_b = b;
    for (int lane = 0; lane < 4; ++lane) {
        const uint32_t gen = vary_gen(t.vary[lane], bar_idx);
        if (gen > 0 && t.len[lane] > 0) {
            vary_generate_bar(t, lane, b, gen, m.vary_buf[lane]);
            m.vary_active[lane] = true;
        } else {
            m.vary_active[lane] = false;
        }
    }
    // If arp returned cleanly from variation to a written bar starting with '.', restore the written arp rate.
    if (arp_was_active && !m.vary_active[2] && t.len[2] > 0 && lane_at(t, 2, b * 17) == '.') {
        const int total = t.bars * 16;
        int restored = 0;
        for (int back = 1; back <= total; ++back) {
            const int ps = ((b * 16 - back) % total + total) % total;
            const int ch = lane_at(t, 2, ps + ps / 16);
            if (ch == '-') { restored = 0; break; }
            if (ch >= '2' && ch <= '4') { restored = ch - '0'; break; }
        }
        m.ar = restored;
    }
}

int active_at(const Music& m, int lane, int i, int st) {
    if (m.t.has_vary && m.vary_active[lane]) return m.vary_buf[lane][st];
    return lane_at(m.t, lane, i);
}
int active_run(const Music& m, int lane, int i, int st) {
    if (m.t.has_vary && m.vary_active[lane]) {
        int r = 1;
        for (int j = st + 1; j < 16; ++j) {
            if (m.vary_buf[lane][j] == '.') ++r;
            else break;
        }
        return r;
    }
    return lane_run(m.t, lane, i);
}

bool tune_same_content(const Tune& a, const Tune& b) {
    if (a.bars != b.bars || a.mode != b.mode || a.has_vary != b.has_vary) return false;
    if (std::memcmp(a.chords, b.chords, size_t(a.bars)) != 0) return false;
    for (int l = 0; l < 4; ++l) {
        if (a.len[l] != b.len[l]) return false;
        if (a.len[l] > 0 && std::memcmp(a.row[l], b.row[l], size_t(a.len[l])) != 0) return false;
        if (a.vary[l].every != b.vary[l].every || a.vary[l].for_bars != b.vary[l].for_bars ||
            a.vary[l].mode != b.vary[l].mode || a.vary[l].has_seed != b.vary[l].has_seed ||
            a.vary[l].seed != b.vary[l].seed) return false;
    }
    return true;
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
    const int b = s / 16;
    const int st = s % 16;
    const uint32_t bar_idx = m.bar_count;
    if (st == 15) ++m.bar_count;
    if (t.has_vary && (m.vary_bar != bar_idx || m.vary_b != b)) mu_refresh_vary(m, b, bar_idx);
    const int i = s + b;
    const int c = int(clampi(t.chords[b] - '0', 0, 6));
    const int tm = t.key >= 6 ? 48 + t.key : 60 + t.key;
    const int ch = active_at(m, 0, i, st);
    int dg = -1;
    if (ch >= '0' && ch <= '9') dg = ch - '0';
    if (ch >= 'a' && ch <= 'e') dg = ch - 'a' + 10;
    if (dg >= 0) {
        const int f = mhz(tm + mdeg(t.mode, dg));
        mu_emit(t.lw, t.lv, f, f, mu_ms(active_run(m, 0, i, st)));
    }
    const int bs = active_at(m, 1, i, st);
    const int off = bs == 'r' ? 0 : bs == 't' ? 2 : bs == 'f' ? 4 : bs == 'o' ? 7 : -1;
    if (off >= 0) {
        const int f = mhz(36 + t.key + mdeg(t.mode, c + off));
        mu_emit(2, 10, f, f, mu_ms(active_run(m, 1, i, st)));
    }
    const int a = active_at(m, 2, i, st);
    if (a == '-') m.ar = 0;
    if (a >= '2' && a <= '4') m.ar = a - '0';
    if (m.ar > 0) {
        m.a0 = mhz(tm + mdeg(t.mode, c));
        m.a1 = mhz(tm + mdeg(t.mode, c + 2));
        m.a2 = mhz(tm + mdeg(t.mode, c + 4));
        if (m.q == 0) mu_arp(0);
    }
    if (m.q == 0) {
        const int dr = active_at(m, 3, i, st) - '0';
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
    bool head = false, seen[5] = {false, false, false, false, false}, seen_vary[4] = {false, false, false, false};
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
        if (tok_is(tk[0], "vary")) {
            if (nt < 2) return fail(line, "vary lane must be lead, bass, arp or drums");
            int vl = -1;
            for (int k = 0; k < 4; ++k)
                if (tok_is(tk[1], kLaneNames[k])) vl = k;
            if (vl < 0) return fail(line, "vary lane must be lead, bass, arp or drums");
            if (seen_vary[vl]) return fail(line, (std::string("vary ") + kLaneNames[vl] + " is given twice").c_str());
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
            seen_vary[vl] = true;
            t.vary[vl] = vr;
            t.has_vary = true;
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
    const bool keep_vary = same && tune_same_content(m.t, t);
    m.t = t;
    if (!same) {
        m.s = 0;
        m.k = 0;
        m.ar = 0;
        m.last = -1;
        m.paused = false;
        m.bar_count = 0;
        m.vary_bar = ~0u;
        m.vary_b = -1;
        for (int l = 0; l < 4; ++l) m.vary_active[l] = false;
    } else if (!keep_vary) {
        m.vary_bar = ~0u;
        m.vary_b = -1;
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

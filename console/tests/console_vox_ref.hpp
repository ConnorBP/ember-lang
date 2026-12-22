// console_vox_ref.hpp - the plain reference renderer of the vox_* tests (plan_BLOCK_GAME.md 5.1). It follows the model in the
// header of console/core/console_vox.cpp but is written the slow way: one ray at a time, the k-th crossing of each axis computed
// from a count (the core adds a step each time), a bounds test on every step (the core folds them into one limit before the
// loop), a floating-point-checked integer square root, and every colour rule spelled out. It reads the world, textures,
// block looks, camera and sky from ember::console::vox::state() and writes what vox::draw writes.
#pragma once
#include "console_vox.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace refvox {

using namespace ember::console::vox;
typedef int64_t I;

// floor(sqrt(n)) by the floating square root and a correction, the other way to the core's integer method.
inline I isqrt_ref(uint64_t n) {
    uint64_t r = uint64_t(std::sqrt((long double)n));
    while (r * r > n) --r;
    while ((r + 1) * (r + 1) <= n) ++r;
    return I(r);
}
inline I flr(I v, int n) { return v >> n; }   // arithmetic shift: the test builds only where >> of a negative is arithmetic

struct Ray {
    I dx, dy, dz;        // the direction, Q14 integers
    I lenq;              // 256 * sqrt(228^2 + u2^2 + v2^2)
};

struct Out {
    uint8_t cb[kRays], glow[kRays];   // glow holds the light plane level 0..100 of each pixel
    uint16_t depth[kRays];
    I steps = 0, lookups = 0, units = 0;
};

// One axis of a walk: the key of its k-th crossing (k = 0, 1, ...).
struct Axis {
    I sgn, td, t0, prio;
    I key(I k) const { return ((t0 + k * td) << 2) | prio; }
};

struct Frame {
    I ex, ey, ez;
    I Fx, Fy, Fz, Rx, Rz, Ux, Uy, Uz;
    I D256;
    I focal;
};

inline Frame make_frame(const State& S) {
    Frame f;
    f.ex = std::min<I>(std::max<I>(S.cx, 0), I(S.sx) * 256 - 1);
    f.ey = std::min<I>(std::max<I>(S.cy, 0), I(S.sy) * 256 - 1);
    f.ez = std::min<I>(std::max<I>(S.cz, 0), I(S.sz) * 256 - 1);
    const I sy = sinq(S.yaw), cy = cosq(S.yaw), sp = sinq(S.pitch), cp = cosq(S.pitch);
    f.Fx = flr(sy * cp, 14); f.Fy = sp; f.Fz = flr(cy * cp, 14);
    f.Rx = cy; f.Rz = -sy;
    f.Ux = -flr(sy * sp, 14); f.Uy = cp; f.Uz = -flr(cy * sp, 14);
    f.D256 = S.dist * 256;
    f.focal = S.focal == kFocals[1] ? kFocals[1] : (S.focal == kFocals[2] ? kFocals[2] : kFocals[0]);
    return f;
}

// Walks one ray. Returns true with the cell, face and crossing parameter of the first block that stops it.
struct Walk {
    bool hit = false;
    I x = 0, y = 0, z = 0, face = 0, t = 0, px = 0, py = 0, pz = 0;   // (px, py, pz): the cell it came from
    I steps = 0;
    int la = 0x87;       // the last air cell the ray passed (the eye cell if that is air, else open sky)
};

// `want(m, ...)` decides whether block m stops the ray; `passhole(...)` is the draw's hole test (it may continue the ray).
template <class Stop>
Walk walk(const State& S, const Frame& f, I dx, I dy, I dz, I tlim, Stop stop) {
    Walk w;
    const I big = I(1) << 40;
    Axis a[3];   // x, y, z
    const I d[3] = {dx, dy, dz};
    const I e[3] = {f.ex, f.ey, f.ez};
    const I size[3] = {S.sx, S.sy, S.sz};
    for (int i = 0; i < 3; ++i) {
        a[i].sgn = d[i] >= 0 ? 1 : -1;
        const I ad = d[i] >= 0 ? (d[i] == 0 ? 1 : d[i]) : -d[i];
        a[i].td = big / ad;
        const I frac = e[i] & 255;
        a[i].t0 = ((a[i].sgn > 0 ? 256 - frac : frac) * a[i].td) >> 8;
        a[i].prio = i == 0 ? 2 : (i == 1 ? 1 : 0);
    }
    I cell[3] = {e[0] >> 8, e[1] >> 8, e[2] >> 8};
    {
        const int m0 = S.cells[(cell[0] * S.sz + cell[2]) * S.sy + cell[1]];
        if (m0 & 0x80) w.la = m0;
    }
    I k[3] = {0, 0, 0};
    for (;;) {
        int ax = 0;
        I best = a[0].key(k[0]);
        for (int i = 1; i < 3; ++i) {
            const I kk = a[i].key(k[i]);
            if (kk < best) { best = kk; ax = i; }
        }
        const I t = best >> 2;
        if (t > tlim) return w;
        const I nc = cell[ax] + a[ax].sgn;
        if (nc < 0 || nc >= size[ax]) return w;   // this crossing leaves the world
        w.px = cell[0]; w.py = cell[1]; w.pz = cell[2];
        cell[ax] = nc;
        ++k[ax];
        ++w.steps;
        const int m = S.cells[(cell[0] * S.sz + cell[2]) * S.sy + cell[1]];
        if (m & 0x80) { w.la = m; continue; }
        w.face = ax == 0 ? (a[0].sgn > 0 ? 0 : 1) : (ax == 1 ? (a[1].sgn > 0 ? 2 : 3) : (a[2].sgn > 0 ? 4 : 5));
        w.t = t;
        w.x = cell[0]; w.y = cell[1]; w.z = cell[2];
        if (stop(m, w)) { w.hit = true; return w; }
    }
}

// the light, written out the slow way: the darkness of an air cell's light bits at night level `night` (0..15) in 1/64 steps, and the
// light plane level of a darkness
inline int dark_ref(int cellv, int night) {
    static const int ksky[8] = {0, 14, 24, 33, 41, 48, 54, 60};
    static const int klamp[16] = {0, 4, 8, 12, 17, 22, 27, 32, 37, 42, 47, 51, 55, 58, 60, 60};
    const int sky = cellv & 7, lamp = (cellv >> 3) & 15;
    const int s = ksky[sky] * (15 - night) / 15, t = klamp[lamp];
    return (60 - std::max(s, t)) * kRange / 60;
}
inline int level_ref(int dark) {
    if (dark < 0) dark = 0;
    if (dark > 255) dark = 255;
    int64_t v = 100 * 4096;
    for (int i = 0; i < dark; ++i) v = (v * 4032) >> 12;
    return int((v + 2048) >> 12);
}

inline int darken(int c, int levels) {
    static const int dk[16] = {0, 0, 1, 2, 3, 4, 5, 6, 0, 8, 9, 10, 11, 12, 13, 4};
    for (int i = 0; i < levels; ++i) c = dk[c];
    return c;
}

inline void draw_ref(const State& S, Out* o) {
    const Frame f = make_frame(S);
    const bool wet = [&] {
        const int m = S.cells[((f.ex >> 8) * S.sz + (f.ez >> 8)) * S.sy + (f.ey >> 8)];
        return !(m & 0x80) && (S.blk[m].flags & kFlagLiquid) != 0;
    }();
    I mark_idx = -1;
    if (S.mark_cell >= 0) {
        const I mx = S.mark_cell & 255, my = (S.mark_cell >> 8) & 255, mz = (S.mark_cell >> 16) & 255;
        if (mx < S.sx && my < S.sy && mz < S.sz) mark_idx = (mx * S.sz + mz) * S.sy + my;
    }
    I steps = 0, lookups = 0, hits = 0;
    for (int py = 0; py < kViewRows; ++py)
        for (int px = 0; px < kViewW; ++px) {
            const int p = py * kViewW + px;
            const I u2 = 2 * px - 159, v2 = 142 - 4 * py;
            const I dx = f.Fx * f.focal + f.Rx * u2 + f.Ux * v2, dy = f.Fy * f.focal + f.Uy * v2, dz = f.Fz * f.focal + f.Rz * u2 + f.Uz * v2;
            const I lenq = isqrt_ref(uint64_t(f.focal * f.focal + u2 * u2 + v2 * v2) << 16);
            const I inv = (I(1) << 42) / lenq;
            const I tlim = (f.D256 * inv) >> 16;
            int colour = -1, glow = 0;
            I depth = kSky;
            // what the hit looks like; a hole in a block with holes sends the ray on, like a miss for that block
            struct Info { int tc = 6; I fa = 0, fb = 0; int u = 0, v = 0; I dist = 0; bool textured = false, near = false; };
            Info info;
            Walk w = walk(S, f, dx, dy, dz, tlim, [&](int m, const Walk& h) {
                const Block& B = S.blk[m];
                if (wet && (B.flags & kFlagLiquid)) return false;
                const I dist = (h.t * lenq) >> 26;
                const int ti = h.face == 3 ? B.top : B.side;
                const bool textured = B.set && ti != kNoTex && S.texset[ti];
                const I dax = h.face < 2 ? std::max<I>(std::llabs(dx), 1) : (h.face < 4 ? std::max<I>(std::llabs(dy), 1) : std::max<I>(std::llabs(dz), 1));
                const bool near = dist * lenq * 64 < 9 * 256 * dax;

                const bool marked = ((h.x * S.sz + h.z) * S.sy + h.y) == mark_idx;
                info = Info();
                info.dist = dist;
                info.textured = textured;
                info.near = near;
                if (!textured) return true;
                info.tc = S.texmain[ti];
                if (near || marked) {
                    auto coord = [&](I e, I d) {
                        const I mag = ((d >= 0 ? d : -d) * h.t) >> 32;
                        return (d >= 0 ? e + mag : e - mag) & 255;
                    };
                    if (h.face < 2) { info.fa = coord(f.ez, dz); info.fb = coord(f.ey, dy); }
                    else if (h.face < 4) { info.fa = coord(f.ex, dx); info.fb = coord(f.ez, dz); }
                    else { info.fa = coord(f.ex, dx); info.fb = coord(f.ey, dy); }
                    info.u = int(info.fa >> 5);
                    info.v = (h.face == 2 || h.face == 3) ? int(info.fb >> 5) : 7 - int(info.fb >> 5);
                    if (near) {
                        const int tx = S.tex[ti][info.v * 8 + info.u];
                        if (tx == 255) {
                            if (B.flags & kFlagHoles) return false;
                        } else {
                            info.tc = tx;
                        }
                    }
                }
                return true;
            });
            steps += w.steps;
            if (w.hit) {
                ++hits;
                const int m = S.cells[(w.x * S.sz + w.z) * S.sy + w.y];
                const Block& B = S.blk[m];
                const bool textured = info.textured;
                const I dist = info.dist;
                int lev = 100;
                if (B.flags & kFlagGlow) {
                    colour = info.tc;
                } else {
                    colour = info.tc;
                    const int fv = w.la;
                    int dk = dark_ref(fv, S.night);
                    // soft corners and smooth light: the front cell and three neighbours in the face's plane
                    if (textured && info.near && (S.cells[(w.px * S.sz + w.pz) * S.sy + w.py] & 0x80) && w.px >= 1 && w.px <= S.sx - 2 &&
                        w.py >= 1 && w.py <= S.sy - 2 && w.pz >= 1 && w.pz <= S.sz - 2) {
                        const int ga = int(info.fa), gb = int(info.fb);
                        const int ax = w.face < 2 ? 2 : 0, bx = w.face < 2 ? 1 : (w.face < 4 ? 2 : 1);   // axis of fa, axis of fb (0 x, 1 y, 2 z)
                        const int sa = ga < 128 ? -1 : 1, sb = gb < 128 ? -1 : 1;
                        auto cellat = [&](int da, int db) {
                            I c[3] = {w.px, w.py, w.pz};
                            c[ax] += da;
                            c[bx] += db;
                            return int(S.cells[(c[0] * S.sz + c[2]) * S.sy + c[1]]);
                        };
                        const int a = cellat(sa, 0), b = cellat(0, sb), d = cellat(sa, sb);
                        if (a != fv || b != fv || d != fv) {
                            const int wa = ga < 128 ? 128 - ga : ga - 127, wb = gb < 128 ? 128 - gb : gb - 127;
                            auto val = [&](int c) { return (c & 0x80) ? dark_ref(c, S.night) : dk + 14; };
                            const int dla = val(a), dlb = val(b), dld = (!(a & 0x80) && !(b & 0x80)) ? dla : val(d);
                            dk = int((I(dk) * (256 - wa) * (256 - wb) + I(dla) * wa * (256 - wb) + I(dlb) * (256 - wa) * wb + I(dld) * wa * wb) >> 16);
                        }
                    }
                    if (S.lamp > 0) {
                        const I dl = (dist * ((I(kRange) << 16) / (S.lamp + S.lamp / 2))) >> 16;
                        if (dl < dk) dk = int(dl);
                    }
                    static const int kfd[6] = {8, 8, 26, 0, 18, 18};
                    dk += kfd[w.face];
                    lev = level_ref(dk);
                }
                const int fv_ = w.la;
                const bool marked = ((w.x * S.sz + w.z) * S.sy + w.y) == mark_idx;
                if (marked && textured) {
                    const bool edge = info.fa < 14 || info.fa > 241 || info.fb < 14 || info.fb > 241;
                    if (edge) { colour = S.mark_col; lev = 100; }
                    else if (S.mark_crack > 0 && kCrackRank[info.v * 8 + info.u] < S.mark_crack * 4) { colour = 0; }
                }
                // fog: the last quarter of the view distance
                int level = 0;
                const I d = f.D256;
                if (dist * 16 >= d * 15) level = 3;
                else if (dist * 8 >= d * 7) level = 2;
                else if (dist * 4 >= d * 3) level = 1;
                if (level > 0 && kBayer[(py & 3) * 4 + (px & 3)] < level * 4) { colour = (fv_ & 7) < 4 ? 0 : S.sky_low; lev = level_ref(kSkyRange * S.night / 15); }
                glow = lev;
                depth = std::min<I>((w.t * f.focal) >> 18, 65534);
            } else {
                // sky by the ray's elevation: sin(e) = dy / |d|, compared without dividing
                const I e = dy * 256;
                if (e >= 5200 * lenq) colour = S.sky_high;
                else if (e >= 3600 * lenq) colour = ((px + py) & 1) ? S.sky_high : S.sky_low;
                else colour = S.sky_low;
                glow = level_ref(kSkyRange * S.night / 15);
            }
            o->cb[p] = uint8_t(colour);
            o->glow[p] = uint8_t(glow);
            o->depth[p] = uint16_t(depth);
        }
    // the far layer: 169 directions
    if ((S.look_flags & 1) && S.pitch <= 600 && S.pitch >= -600) {
        int hy[kViewW];
        for (int i = 0; i < kViewW; ++i) hy[i] = 1000;
        bool have = false;
        I lpx = 0, lpy = 0;
        for (int a = -84; a <= 84; ++a) {
            const I az = (S.yaw + I(a) * 6) & 4095;
            const I dx = sinq(az), dz = cosq(az);
            bool any = false;
            I best = 0;
            for (I d = S.dist - 1; d <= 56; d += 2) {
                const I x = flr(f.ex + flr(dx * d, 6), 8), z = flr(f.ez + flr(dz * d, 6), 8);
                if (x < 0 || x >= S.sx || z < 0 || z >= S.sz) break;
                ++lookups;
                const I h = S.top[x * S.sz + z];
                const I e = ((h * 256 - f.ey) * 256) / d;
                if (!any || e > best) { best = e; any = true; }
            }
            if (!any) { have = false; continue; }
            const I hv = flr(best, 2);
            const I fw = flr(f.Fx * dx + f.Fy * hv + f.Fz * dz, 14);
            if (fw <= 512) { have = false; continue; }
            const I rt = flr(f.Rx * dx + f.Rz * dz, 14);
            const I up = flr(f.Ux * dx + f.Uy * hv + f.Uz * dz, 14);
            const I px = flr((rt * f.focal) / fw + 159, 1);
            const I py = flr(142 - (up * f.focal) / fw, 2);
            if (have && px > lpx)
                for (I q = std::max<I>(lpx, 0); q <= std::min<I>(px, 159); ++q) {
                    const I yy = lpy + (py - lpy) * (q - lpx) / (px - lpx);
                    if (yy < hy[q]) hy[q] = int(yy);
                }
            have = true;
            lpx = px;
            lpy = py;
        }
        for (int px = 0; px < kViewW; ++px)
            if (hy[px] < 1000)
                for (int py = std::max(hy[px], 0); py < kViewRows; ++py)
                    if (o->depth[py * kViewW + px] == kSky) o->cb[py * kViewW + px] = uint8_t(S.sky_high);
    }
    o->steps = steps;
    o->lookups = lookups;
    o->units = ((160 * 144) >> 4) + kRays + (steps >> 1) + (lookups >> 1) + (hits >> 3);
}

// The centre ray of vox_pick.
inline I pick_ref(const State& S, I reach, I* steps_out) {
    const Frame f = make_frame(S);
    const I dx = f.Fx * f.focal, dy = f.Fy * f.focal, dz = f.Fz * f.focal;
    reach = std::min<I>(std::max<I>(reach, 0), 32 * 256);
    const I tlim = (reach * ((I(1) << 42) / (f.focal * 256))) >> 16;
    Walk w = walk(S, f, dx, dy, dz, tlim, [&](int m, const Walk&) { return (S.blk[m].flags & (kFlagLiquid | kFlagNoTarget)) == 0; });
    *steps_out = w.steps;
    if (!w.hit) return -1;
    return w.x | (w.y << 8) | (w.z << 16) | (w.face << 24);
}

}  // namespace refvox

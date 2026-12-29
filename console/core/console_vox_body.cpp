// console_vox_body.cpp - bodies made of boxes, drawn by the processor (console_vox_body.hpp): boats and carts.
//
// A model is up to 16 boxes in sixteenths of a block round its foot, with block pictures on them. Each box is turned into the screen, its outline (the convex hull of its eight corners, the
// edges that pass the eye's plane cut there) gives the first and last pixel of every row, and only those pixels are asked: the ray of the pixel is cut with the box's three pairs of planes, the
// nearest hit of the body is kept for the pixel. The pixel goes out with its own distance, so land in front of it hides it exactly where the land is nearer, pixel by pixel.
// Floats only where they are exact enough to be equal on every build (no fused multiply-add: the core is built with -ffp-contract=off).
#include "console_vox_body.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "console_vox_gpu.hpp"
#include "console_vox_internal.hpp"

namespace ember::console::vox {

namespace {
constexpr int kScreenW = 160, kScreenH = 144;
struct BodyBox { float lo[3], hi[3]; int side, top; bool glow; };
struct Model { int n = 0; BodyBox b[kBodyBoxes]; };
Model g_model[kBodyModels];
int g_mode = 0;
int64_t g_stat[5] = {0, 0, 0, 0, 0};
}  // namespace

void body_reset() { for (Model& m : g_model) m.n = 0; }
void body_test_mode(int mode) { g_mode = mode; }
int64_t body_test_stat(int which) { return which >= 0 && which < 5 ? g_stat[which] : 0; }
int body_boxes(int m) { return m >= 0 && m < kBodyModels ? g_model[m].n : 0; }

void body_model(int m, int64_t lo, int64_t hi, int64_t tex) {
    if (m < 0 || m >= kBodyModels) return;
    Model& M = g_model[m];
    if (lo < 0 && hi < 0) { M.n = 0; return; }
    if (M.n >= kBodyBoxes) return;
    BodyBox& b = M.b[M.n++];
    for (int a = 0; a < 3; ++a) {
        const float l = float(int((lo >> (a * 8)) & 255) - 128) * (1.0f / 16.0f), h = float(int((hi >> (a * 8)) & 255) - 128) * (1.0f / 16.0f);
        b.lo[a] = std::min(l, h); b.hi[a] = std::max(l, h);   // either order of the corners
    }
    b.side = int(tex & 255); b.top = int((tex >> 8) & 255); b.glow = (tex & 65536) != 0;
}

namespace {
struct Pt { float x, y; };
// The convex hull of up to 24 points (monotone chain; `out` has room for 48); returns how many of `out` are used (1 for one point, 2 for a line).
int hull(Pt* p, int n, Pt* out) {
    std::sort(p, p + n, [](const Pt& a, const Pt& b) { return a.x < b.x || (a.x == b.x && a.y < b.y); });
    if (n <= 2) { for (int i = 0; i < n; ++i) out[i] = p[i]; return n; }
    auto cross = [](const Pt& o, const Pt& a, const Pt& b) { return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x); };
    int k = 0;
    for (int i = 0; i < n; ++i) { while (k >= 2 && cross(out[k - 2], out[k - 1], p[i]) <= 0.0f) --k; out[k++] = p[i]; }
    for (int i = n - 2, t = k + 1; i >= 0; --i) { while (k >= t && cross(out[k - 2], out[k - 1], p[i]) <= 0.0f) --k; out[k++] = p[i]; }
    return k > 1 ? k - 1 : k;
}
inline float safe(float d) { return d >= 0.0f ? std::max(d, 1e-20f) : std::min(d, -1e-20f); }
}  // namespace

int64_t body_draw(int m, int64_t x, int64_t y, int64_t z, int yaw, int pitch, int roll, int lit, const SpriteSink& sink, int64_t* units) {
    *units = 1;
    g_stat[0] = g_stat[1] = g_stat[2] = g_stat[3] = g_stat[4] = 0;
    const State& S = state();
    if (m < 0 || m >= kBodyModels || !S.cells) return 0;
    const bool by_depth = S.drawn;
    if (!by_depth && !(S.shaded && sink.put_z)) return 0;   // no picture of the land this tick: nothing to sort against
    const Model& M = g_model[m];
    if (M.n == 0) return 0;
    lit = std::min(std::max(lit, 0), 100);
    float c[kCamValues];
    camera(c);
    int64_t hx = 0, hz = 0;
    if (S.endless) window_home(&hx, &hz);
    const float P[3] = {float((double(x) - double(hx) * 256.0) * (1.0 / 256.0)), float(y) * (1.0f / 256.0f), float((double(z) - double(hz) * 256.0) * (1.0 / 256.0))};
    const float kq = 1.0f / 16384.0f, sy = float(sinq(yaw)) * kq, cy = float(cosq(yaw)) * kq, sp = float(sinq(pitch)) * kq, cp = float(cosq(pitch)) * kq, sr = float(sinq(roll)) * kq, cr = float(cosq(roll)) * kq;
    // A[a] is the body's axis a (X right, Y up, Z ahead) in world places
    float A[3][3] = {{cy, 0, -sy}, {0, 1, 0}, {sy, 0, cy}};
    for (int a = 0; a < 3; ++a) { const float Y = A[1][a], Z = A[2][a]; A[1][a] = Y * cp - Z * sp; A[2][a] = Z * cp + Y * sp; }
    for (int a = 0; a < 3; ++a) { const float X = A[0][a], Y = A[1][a]; A[0][a] = X * cr + Y * sr; A[1][a] = Y * cr - X * sr; }
    auto into = [&](const float* v, float* o) { for (int a = 0; a < 3; ++a) o[a] = v[0] * A[a][0] + v[1] * A[a][1] + v[2] * A[a][2]; };   // a world vector in the body's axes
    float o[3], F[3], R[3], U[3];
    { const float r[3] = {c[0] - P[0], c[1] - P[1], c[2] - P[2]}; into(r, o); into(c + 3, F); into(c + 6, R); into(c + 9, U); }
    if (!std::isfinite(o[0]) || !std::isfinite(o[1]) || !std::isfinite(o[2]) || o[0] * o[0] + o[1] * o[1] + o[2] * o[2] > float(kBodyReach) * float(kBodyReach)) return 0;
    // The charge follows the work, also the work that reaches no pixel (a cart must not get it free): 8 a box of the model for its corners, a unit for every row of a box's outline,
    // a unit for every pixel looked at and one for every pixel drawn, and a sixteenth for every pixel of the rectangle round the boxes (it is cleared and read once).
    int64_t rows = 0;
    *units = 24 + 8 * int64_t(M.n);
    float face[3][2];   // the light of a face by its direction, as `land` has it for blocks
    for (int a = 0; a < 3; ++a) for (int h = 0; h < 2; ++h) { const float g = h ? 1.0f : -1.0f, ny = A[a][1] * g; face[a][h] = A[a][0] * A[a][0] * 0.84f + A[a][2] * A[a][2] * 0.72f + ny * ny * (ny > 0.0f ? 1.0f : 0.55f); }
    const float k = 2.0f / c[12], ik = 1.0f / k;
    static float zb[kScreenH][kScreenW];
    static uint8_t cb[kScreenH][kScreenW], lb[kScreenH][kScreenW];
    struct Span { int y0, y1; int16_t l[kScreenH], r[kScreenH]; };
    static Span sp_[kBodyBoxes];
    int X0 = kScreenW, X1 = -1, Y0 = kScreenH, Y1 = -1;
    const float near = 0.01f;   // under the 0.02 a pixel's hit must pass, so the outline is a little wider than any pixel that can hit
    bool live[kBodyBoxes];
    for (int i = 0; i < M.n; ++i) {   // the rows of each box on the screen
        const BodyBox& b = M.b[i];
        live[i] = false;
        float V[8][3];
        for (int q = 0; q < 8; ++q) {
            const float p[3] = {(q & 1 ? b.hi : b.lo)[0] - o[0], (q & 2 ? b.hi : b.lo)[1] - o[1], (q & 4 ? b.hi : b.lo)[2] - o[2]};
            V[q][0] = p[0] * R[0] + p[1] * R[1] + p[2] * R[2]; V[q][1] = p[0] * U[0] + p[1] * U[1] + p[2] * U[2]; V[q][2] = p[0] * F[0] + p[1] * F[1] + p[2] * F[2];
        }
        Pt pts[24]; int np = 0;
        auto add = [&](float a, float u, float w) { pts[np++] = {79.5f + a * ik / w, 71.5f - u * ik / w}; };
        for (int q = 0; q < 8; ++q) {
            if (V[q][2] >= near) add(V[q][0], V[q][1], V[q][2]);
            for (int e = 1; e < 8; e <<= 1) if (!(q & e)) { const float* a = V[q]; const float* d = V[q | e]; if ((a[2] >= near) != (d[2] >= near)) { const float t = (near - a[2]) / (d[2] - a[2]); add(a[0] + (d[0] - a[0]) * t, a[1] + (d[1] - a[1]) * t, near); } }
        }
        if (np == 0) continue;
        if (g_mode == 4) { bool behind = false; for (int q = 0; q < 8; ++q) behind = behind || V[q][2] < near; if (behind) continue; }   // a control: a box with a corner behind the eye is dropped
        Pt h[48]; const int nh = hull(pts, np, h);
        float ymin = 1e30f, ymax = -1e30f;
        for (int j = 0; j < nh; ++j) { ymin = std::min(ymin, h[j].y); ymax = std::max(ymax, h[j].y); }
        if (!(ymax >= 0.0f) || !(ymin <= float(kScreenH - 1))) continue;
        Span& s = sp_[i];
        s.y0 = std::max(int(std::floor(std::max(ymin, -1.0f))) - 1, 0); s.y1 = std::min(int(std::floor(std::min(ymax, 1e4f))) + 1, kScreenH - 1);
        bool any = false;
        rows += s.y1 - s.y0 + 1;
        for (int j = s.y0; j <= s.y1; ++j) {
            float lo = 1e30f, hi = -1e30f; const float fy = float(j);
            for (int e = 0; e < nh; ++e) {
                const Pt a = h[e], d = h[(e + 1) % nh];
                const float ya = std::min(a.y, d.y), yb = std::max(a.y, d.y);
                if (fy < ya - 0.02f || fy > yb + 0.02f) continue;   // a pixel row's centre is a whole number; a hair of slack so a vertex exactly on a row is not lost
                if (yb - ya < 1e-4f) { lo = std::min(lo, std::min(a.x, d.x)); hi = std::max(hi, std::max(a.x, d.x)); continue; }
                const float fc = std::min(std::max(fy, ya), yb), t = (fc - a.y) / (d.y - a.y), xx = a.x + (d.x - a.x) * t;
                lo = std::min(lo, xx); hi = std::max(hi, xx);
            }
            if (g_mode == 2) { lo = -1e30f; hi = 1e30f; }
            if (g_mode == 3) { lo += 2.0f; hi -= 2.0f; }
            if (lo > hi) { s.l[j] = 1; s.r[j] = 0; continue; }
            s.l[j] = int16_t(std::max(int(std::floor(std::min(std::max(lo, -4.0f), 400.0f))) - 1, 0)); s.r[j] = int16_t(std::min(int(std::floor(std::min(std::max(hi, -4.0f), 400.0f))) + 1, kScreenW - 1));
            if (s.l[j] <= s.r[j]) { any = true; X0 = std::min(X0, int(s.l[j])); X1 = std::max(X1, int(s.r[j])); }
        }
        if (!any) continue;
        live[i] = true;
        Y0 = std::min(Y0, s.y0); Y1 = std::max(Y1, s.y1);
    }
    *units += rows; g_stat[3] = rows;
    if (X1 < X0 || Y1 < Y0) return 0;
    const int64_t area = int64_t(X1 - X0 + 1) * (Y1 - Y0 + 1);
    for (int j = Y0; j <= Y1; ++j) for (int i = X0; i <= X1; ++i) zb[j][i] = 1.0e9f;
    int64_t touched = 0, boxes = 0;
    for (int n = 0; n < M.n; ++n) {
        if (!live[n]) continue;
        ++boxes;
        const BodyBox& b = M.b[n]; const Span& s = sp_[n];
        float lo[3], hi[3]; for (int a = 0; a < 3; ++a) { lo[a] = b.lo[a] - o[a]; hi[a] = b.hi[a] - o[a]; }
        const bool hs = b.side >= 0 && b.side < kTextures && S.texset[b.side], ht = b.top >= 0 && b.top < kTextures && S.texset[b.top];
        const float mid = ((lo[0] + hi[0]) * F[0] + (lo[1] + hi[1]) * F[1] + (lo[2] + hi[2]) * F[2]) * 0.5f;   // the distance of the middle (a control)
        for (int j = s.y0; j <= s.y1; ++j) {
            const int xa = s.l[j], xb = s.r[j];
            if (xa > xb) continue;
            touched += xb - xa + 1;
            const float v = (71.5f - float(j)) * k, a0 = (0.0f - 79.5f) * k;   // from pixel 0, so a pixel's ray is the same whatever span it is reached by
            const float r0 = F[0] + U[0] * v + R[0] * a0, r1 = F[1] + U[1] * v + R[1] * a0, r2 = F[2] + U[2] * v + R[2] * a0, s0 = R[0] * k, s1 = R[1] * k, s2 = R[2] * k;
            float* zr = zb[j]; uint8_t* cr_ = cb[j]; uint8_t* lr = lb[j];
            for (int i = xa; i <= xb; ++i) {
                const float fi = float(i);
                const float d0 = safe(r0 + s0 * fi), d1 = safe(r1 + s1 * fi), d2 = safe(r2 + s2 * fi);
                const float i0 = 1.0f / d0, i1 = 1.0f / d1, i2 = 1.0f / d2, p0 = lo[0] * i0, q0 = hi[0] * i0, p1 = lo[1] * i1, q1 = hi[1] * i1, p2 = lo[2] * i2, q2 = hi[2] * i2;
                const float n0 = std::min(p0, q0), n1 = std::min(p1, q1), n2 = std::min(p2, q2), t = std::max(n0, std::max(n1, n2)), e = std::min(std::max(p0, q0), std::min(std::max(p1, q1), std::max(p2, q2)));
                if (!(t <= e && t > 0.02f)) continue;
                const float tz = g_mode == 1 ? mid : t;
                if (tz >= zr[i]) continue;
                const int ax = t == n1 ? 1 : (t == n0 ? 0 : 2); const float dd = ax == 0 ? d0 : (ax == 1 ? d1 : d2);
                const float u = ax == 0 ? d2 * t - lo[2] : d0 * t - lo[0], w = ax == 1 ? d2 * t - lo[2] : hi[1] - d1 * t;
                const int ti = ax == 1 ? b.top : b.side, col = (ax == 1 ? ht : hs) ? S.tex[ti][(int(w * 8.0f) & 7) * 8 + (int(u * 8.0f) & 7)] : 6;
                if (col > 15) continue;
                zr[i] = tz; cr_[i] = uint8_t(col); lr[i] = b.glow ? uint8_t(100) : uint8_t(std::min(100, int(float(lit) * face[ax][dd < 0.0f])));
            }
        }
    }
    int64_t drawn = 0;
    for (int j = Y0; j <= Y1; ++j) for (int i = X0; i <= X1; ++i) {
        if (!(zb[j][i] < 1.0e8f)) continue;
        const int zz = int(std::min(zb[j][i], 255.0f) * 256.0f);
        if (by_depth) { if (zz >= S.depth[(j >> 1) * kViewW + i]) continue; sink.put(sink.ctx, i, j, cb[j][i], lb[j][i]); }
        else sink.put_z(sink.ctx, i, j, cb[j][i], lb[j][i], zz);
        ++drawn;
    }
    g_stat[0] = touched; g_stat[1] = boxes; g_stat[2] = drawn; g_stat[4] = area;
    *units += touched + drawn + (area >> 4);   // calibrated against the wall time (vox_wall_test.cjs, the interpreter build), also for boxes beside the screen and in its corners
    return drawn;
}

}  // namespace ember::console::vox

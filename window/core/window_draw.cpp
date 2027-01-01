// window_draw.cpp - the draw list: the natives of @on_draw, sprites (from text rows, or a picture of the page's by name), the font, and
// ew_draw, which runs @on_draw so that it cannot change the result. Plan sections 2.3, 2.8 and 3; the layout of every command is in the header.
#include "window_internal.hpp"

#include <cmath>

namespace ember::window {
namespace {
#include "console_font.inc"   // kFont3x5: the console's 3 x 5 letters (a to z drawn as A to Z)

EwRun& R() { return *current(); }
#define GATE(n, ret) if (!enter(n)) return ret

inline uint32_t fbits(double v) {
    const float f = float(v);
    uint32_t u; std::memcpy(&u, &f, 4); return u;
}
// 0xRRGGBBAA as the game writes it -> the word whose bytes in memory are r, g, b, a
inline uint32_t cword(uint32_t c) { return (c >> 24) | ((c >> 16) & 0xFF) << 8 | ((c >> 8) & 0xFF) << 16 | (c & 0xFF) << 24; }

void emit(EwRun& r, uint32_t op, std::initializer_list<uint32_t> w) {
    charge(4);
    const uint32_t words = uint32_t(w.size()) + 1;
    if (r.list.size() + words > kMaxDrawWords) { ++r.cut; return; }
    r.list.push_back(op | words << 8);
    r.list.insert(r.list.end(), w.begin(), w.end());
}

inline double place(const DrawState& d, int64_t v) { return double(clampi(v, -kDrawPlace, kDrawPlace)) / double(d.unit); }
inline double zoomf(const DrawState& d) { return double(d.zoom) / 256.0; }
inline double px(const DrawState& d, int64_t x) { return (place(d, x) - d.camf_x) * zoomf(d); }
inline double py(const DrawState& d, int64_t y) { return (place(d, y) - d.camf_y) * zoomf(d); }
inline double size_of(const DrawState& d, int64_t v) { return place(d, v) * zoomf(d); }

// ---- state ----
void n_cls(int64_t c) { GATE(N_cls, ); emit(R(), EW_D_CLEAR, {cword(uint32_t(c))}); }
void n_color(int64_t c) { GATE(N_color, ); R().ds.color = uint32_t(c); charge(1); }
void n_tint(int64_t c) { GATE(N_tint, ); R().ds.tint = uint32_t(c); }
void n_unit(int64_t u) { GATE(N_unit, ); R().ds.unit = clampi(u, 1, 65536); }
void n_pen(int64_t t) { GATE(N_pen, ); R().ds.pen = clampi(t, 0, kDrawPlace); }
void n_scale(int64_t sx, int64_t sy) { GATE(N_scale, ); R().ds.scale_x = clampi(sx, 0, 65536); R().ds.scale_y = clampi(sy, 0, 65536); }
void n_turn(int64_t t) { GATE(N_turn, ); R().ds.turn = ((t % 4096) + 4096) % 4096; }
void n_camera(int64_t x, int64_t y) {
    GATE(N_camera, );
    DrawState& d = R().ds;
    d.camf_x = place(d, x); d.camf_y = place(d, y);
    d.cam_x = x; d.cam_y = y;
}
void n_zoom(int64_t z) { GATE(N_zoom, ); R().ds.zoom = clampi(z, 1, 1 << 20); }
void n_clip(int64_t x, int64_t y, int64_t w, int64_t h) {
    GATE(N_clip, );
    EwRun& r = R();
    const DrawState& d = r.ds;
    emit(r, EW_D_CLIP, {fbits(place(d, x)), fbits(place(d, y)), fbits(w > 0 ? place(d, w) : 0), fbits(h > 0 ? place(d, h) : 0)});
}
void n_noclip() { GATE(N_noclip, ); emit(R(), EW_D_NOCLIP, {}); }
void n_cursor(int64_t x, int64_t y) {
    GATE(N_cursor, );
    DrawState& d = R().ds;
    d.cur_x = clampi(x, -kDrawPlace, kDrawPlace); d.cur_y = clampi(y, -kDrawPlace, kDrawPlace); d.cur_x0 = d.cur_x;
}
void n_textsize(int64_t s) { GATE(N_textsize, ); R().ds.tsize = clampi(s, 1, kDrawPlace); }
int64_t n_alpha() { GATE(N_alpha, 0); return R().alpha_now; }
int64_t n_view_w() { GATE(N_view_w, 0); return R().draw_w; }
int64_t n_view_h() { GATE(N_view_h, 0); return R().draw_h; }

// ---- shapes ----
void n_rect(int64_t x, int64_t y, int64_t w, int64_t h) {
    GATE(N_rect, );
    EwRun& r = R(); const DrawState& d = r.ds;
    if (w <= 0 || h <= 0) return charge(4);
    emit(r, EW_D_RECT, {fbits(px(d, x)), fbits(py(d, y)), fbits(size_of(d, w)), fbits(size_of(d, h)), cword(d.color)});
}
void n_rectb(int64_t x, int64_t y, int64_t w, int64_t h) {
    GATE(N_rectb, );
    EwRun& r = R(); const DrawState& d = r.ds;
    if (w <= 0 || h <= 0 || d.pen <= 0) return charge(4);
    emit(r, EW_D_FRAME, {fbits(px(d, x)), fbits(py(d, y)), fbits(size_of(d, w)), fbits(size_of(d, h)), fbits(size_of(d, d.pen)), cword(d.color)});
}
void n_line(int64_t x0, int64_t y0, int64_t x1, int64_t y1) {
    GATE(N_line, );
    EwRun& r = R(); const DrawState& d = r.ds;
    if (d.pen <= 0) return charge(4);
    emit(r, EW_D_LINE, {fbits(px(d, x0)), fbits(py(d, y0)), fbits(px(d, x1)), fbits(py(d, y1)), fbits(size_of(d, d.pen)), cword(d.color)});
}
void n_circ(int64_t x, int64_t y, int64_t rad) {
    GATE(N_circ, );
    EwRun& r = R(); const DrawState& d = r.ds;
    if (rad <= 0) return charge(4);
    emit(r, EW_D_DISC, {fbits(px(d, x)), fbits(py(d, y)), fbits(size_of(d, rad)), cword(d.color)});
}
void n_circb(int64_t x, int64_t y, int64_t rad) {
    GATE(N_circb, );
    EwRun& r = R(); const DrawState& d = r.ds;
    if (rad <= 0 || d.pen <= 0) return charge(4);
    emit(r, EW_D_RING, {fbits(px(d, x)), fbits(py(d, y)), fbits(size_of(d, rad)), fbits(size_of(d, d.pen)), cword(d.color)});
}
void n_spr(int64_t id, int64_t x, int64_t y, int64_t flags) {
    GATE(N_spr, );
    EwRun& r = R(); const DrawState& d = r.ds;
    if (id < 0 || id >= kSprites || r.sprites[id].kind == 0 || d.scale_x == 0 || d.scale_y == 0) return charge(4);
    const double sx = double(d.scale_x) / 256.0 * zoomf(d), sy = double(d.scale_y) / 256.0 * zoomf(d);
    const double a = double(d.turn) * (2.0 * 3.14159265358979323846 / 4096.0);
    emit(r, EW_D_SPRITE, {uint32_t(id) | uint32_t(flags & 3) << 16, fbits(px(d, x)), fbits(py(d, y)), fbits(sx), fbits(sy), fbits(a), cword(d.tint)});
}

// ---- text ----
constexpr int64_t kCursorLimit = int64_t(1) << 30;
void text_command(EwRun& r, const char* s, size_t n) {
    DrawState& d = r.ds;
    if (n == 0) return;
    const uint32_t nwords = uint32_t((n + 3) / 4);
    uint32_t pad[kMaxTextBytes / 4 + 1] = {};
    std::memcpy(pad, s, n);
    charge(4);
    const uint32_t words = 6 + nwords;
    if (r.list.size() + words > kMaxDrawWords) { ++r.cut; return; }
    r.list.push_back(EW_D_TEXT | words << 8);
    r.list.push_back(fbits(px(d, d.cur_x)));
    r.list.push_back(fbits(py(d, d.cur_y)));
    r.list.push_back(fbits(size_of(d, d.tsize)));
    r.list.push_back(cword(d.color));
    r.list.push_back(uint32_t(n));
    r.list.insert(r.list.end(), pad, pad + nwords);
}
void keep_cursor(DrawState& d) { d.cur_x = clampi(d.cur_x, -kCursorLimit, kCursorLimit); d.cur_y = clampi(d.cur_y, -kCursorLimit, kCursorLimit); }
void put_text(EwRun& r, const uint8_t* p, int64_t len) {
    DrawState& d = r.ds;
    int64_t drawn = 0, i = 0;
    while (i < len) {
        if (p[i] == '\n') { d.cur_x = d.cur_x0; d.cur_y += 6 * d.tsize; keep_cursor(d); ++i; continue; }
        int64_t j = i;
        while (j < len && p[j] != '\n') ++j;
        int64_t take = std::min<int64_t>(j - i, int64_t(kMaxTextBytes) - drawn);
        if (take > 0) { text_command(r, reinterpret_cast<const char*>(p + i), size_t(take)); drawn += take; }
        d.cur_x += 4 * d.tsize * (j - i);
        keep_cursor(d);
        i = j;
    }
}
void n_text(uint8_t* p, int64_t len) {
    GATE(N_text, );
    if (!p || len <= 0) return;
    charge(len >> 2);
    put_text(R(), p, len);
}
int64_t n_textw(uint8_t* p, int64_t len) {
    GATE(N_textw, 0);
    if (!p || len <= 0) return 0;
    charge(len >> 2);
    int64_t chars = 0, best = 0;
    for (int64_t i = 0; i < len; ++i) {
        if (p[i] == '\n') { chars = 0; continue; }
        ++chars;
        best = std::max(best, chars);
    }
    return best > 0 ? best * 4 * R().ds.tsize - R().ds.tsize : 0;
}
void put_digits(int64_t v, int64_t minw) {
    EwRun& r = R();
    char buf[40];
    int n = 0;
    const bool neg = v < 0;
    uint64_t u = neg ? uint64_t(0) - uint64_t(v) : uint64_t(v);
    do { buf[n++] = char('0' + u % 10); u /= 10; } while (u && n < 20);
    while (n < minw && n < 20) buf[n++] = '0';
    if (neg) buf[n++] = '-';
    std::reverse(buf, buf + n);
    put_text(r, reinterpret_cast<const uint8_t*>(buf), n);
}
void n_num(int64_t v) { GATE(N_num, ); put_digits(v, 1); }
void n_numz(int64_t v, int64_t digits) { GATE(N_numz, ); put_digits(v, clampi(digits, 1, 19)); }

// ---- sprites (@entry) ----
int hexval(unsigned char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    if (ch == '.') return 255;
    return -1;
}
constexpr int64_t kMaxSpriteText = int64_t(kSpriteMost) * (kSpriteMost + 2);
// text rows -> pixels; false with the reason in `why`
bool parse_rows(const uint8_t* p, int64_t len, int sid, SpriteSlot& s, std::string& why) {
    auto fail = [&](const std::string& m) { why = "sprite " + std::to_string(sid) + ": " + m; return false; };
    if (!p || len <= 0) return fail("empty");
    if (len > kMaxSpriteText) return fail("source too large (at most " + std::to_string((long long)kMaxSpriteText) + " bytes)");
    s.idx.clear();
    int x = 0, rows = 0, width = 0;
    auto end_row = [&]() -> bool {
        if (x == 0) return true;
        if (rows == 0) width = x;
        else if (x != width) return fail("row " + std::to_string(rows + 1) + " has " + std::to_string(x) + " px, expected " + std::to_string(width));
        ++rows;
        x = 0;
        return true;
    };
    for (int64_t i = 0; i < len; ++i) {
        const unsigned char ch = p[i];
        if (ch == '\n' || ch == '\r') { if (!end_row()) return false; continue; }
        if (ch == ' ' || ch == '\t') continue;
        const int v = hexval(ch);
        if (v < 0) {
            char m[64];
            if (ch >= 32 && ch <= 126) std::snprintf(m, sizeof m, "bad char '%c' (use 0-9 a-f or .)", char(ch));
            else std::snprintf(m, sizeof m, "bad byte 0x%02x (use 0-9 a-f or .)", unsigned(ch));
            return fail(m);
        }
        if (x >= kSpriteMost) return fail("row " + std::to_string(rows + 1) + " is wider than " + std::to_string(kSpriteMost) + " px");
        if (rows >= kSpriteMost) return fail("taller than " + std::to_string(kSpriteMost) + " rows");
        s.idx.push_back(uint8_t(v));
        ++x;
    }
    if (!end_row()) return false;
    if (rows == 0) return fail("empty");
    s.w = width; s.h = rows;
    return true;
}
void n_sprite(uint8_t* p, int64_t len, int64_t id) {
    GATE(N_sprite, );
    EwRun& r = R();
    charge(len > 0 ? len >> 3 : 0);
    if (id < 0 || id >= kSprites) return native_trap("sprite: id " + std::to_string((long long)id) + " is outside 0 to 255");
    SpriteSlot s;
    s.kind = 1;
    std::string why;
    if (!parse_rows(p, len, int(id), s, why)) return native_trap(why);
    r.sprites[id] = std::move(s);
}
void n_image(uint8_t* p, int64_t len, int64_t id) {
    GATE(N_image, );
    EwRun& r = R();
    charge(len > 0 ? len >> 3 : 0);
    if (id < 0 || id >= kSprites) return native_trap("image: id " + std::to_string((long long)id) + " is outside 0 to 255");
    if (!p || len < 1 || len > int64_t(kMaxImageName)) return native_trap("image: the name has 1 to " + std::to_string(kMaxImageName) + " bytes");
    SpriteSlot s;
    s.kind = 2;
    s.name.assign(reinterpret_cast<const char*>(p), size_t(len));
    r.sprites[id] = std::move(s);
}
void n_palette_set(int64_t i, int64_t rgba) {
    GATE(N_palette_set, );
    EwRun& r = R();
    if (i < 0 || i >= kPalette) return native_trap("palette_set: colour " + std::to_string((long long)i) + " is outside 0 to 15");
    r.palette[i] = uint32_t(rgba);
    for (auto& s : r.sprites) s.rgba_ok = false;
}
}  // namespace

void register_draw_natives(std::unordered_map<std::string, NativeSig>& m) {
    add_native(m, N_sprite, (void*)&n_sprite); add_native(m, N_image, (void*)&n_image); add_native(m, N_palette_set, (void*)&n_palette_set);
    add_native(m, N_alpha, (void*)&n_alpha); add_native(m, N_view_w, (void*)&n_view_w); add_native(m, N_view_h, (void*)&n_view_h);
    add_native(m, N_cls, (void*)&n_cls); add_native(m, N_color, (void*)&n_color); add_native(m, N_tint, (void*)&n_tint);
    add_native(m, N_unit, (void*)&n_unit); add_native(m, N_pen, (void*)&n_pen);
    add_native(m, N_rect, (void*)&n_rect); add_native(m, N_rectb, (void*)&n_rectb); add_native(m, N_line, (void*)&n_line);
    add_native(m, N_circ, (void*)&n_circ); add_native(m, N_circb, (void*)&n_circb);
    add_native(m, N_spr, (void*)&n_spr); add_native(m, N_scale, (void*)&n_scale); add_native(m, N_turn, (void*)&n_turn);
    add_native(m, N_camera, (void*)&n_camera); add_native(m, N_zoom, (void*)&n_zoom);
    add_native(m, N_clip, (void*)&n_clip); add_native(m, N_noclip, (void*)&n_noclip);
    add_native(m, N_cursor, (void*)&n_cursor); add_native(m, N_textsize, (void*)&n_textsize);
    add_native(m, N_text, (void*)&n_text); add_native(m, N_num, (void*)&n_num); add_native(m, N_numz, (void*)&n_numz);
    add_native(m, N_textw, (void*)&n_textw);
}

void draw_reset(EwRun& r) {
    r.ds = DrawState{};
    r.list.clear();
    r.cut = 0;
}

// ---- ew_draw: @on_draw, and nothing it does stays ------------------------------------------------------------------------------
int32_t draw_run(EwRun& r, int32_t alpha, int32_t vw, int32_t vh) {
    RunScope scope(&r);
    draw_reset(r);
    r.draw_line.clear();
    r.alpha_now = int32_t(clampi(alpha, 0, 255));
    if (r.view_mode == EW_VIEW_FIT) { r.draw_w = r.view_w; r.draw_h = r.view_h; }
    else { r.draw_w = int32_t(clampi(vw, r.view_w, 32767)); r.draw_h = int32_t(clampi(vh, r.view_h, 32767)); }
    if (r.read->draw_slot < 0) return 0;
    // what @on_draw could change and keep: the globals block, and the memory of the growable lists (a list's elements are not in the block)
    const uint8_t* const at = block(r);
    r.draw_block.assign(at, at + r.store.size());
    r.draw_spans.clear();
    r.draw_bytes.clear();
    if (r.lists && !faults().no_list_copy) {
        for (const ListPlace& pl : r.read->places) {
            ListStore::View v;
            if (!r.lists->view(pl.off, &v)) continue;
            const struct { const uint8_t* p; int64_t n; } parts[3] = {{v.keys, v.ksz ? v.len * int64_t(v.ksz) : 0}, {v.values, v.len * int64_t(v.esz)}, {v.letters, v.letters_len}};
            for (const auto& q : parts)
                if (q.p && q.n > 0) {
                    r.draw_spans.push_back({const_cast<uint8_t*>(q.p), r.draw_bytes.size(), size_t(q.n)});
                    r.draw_bytes.insert(r.draw_bytes.end(), q.p, q.p + q.n);
                }
        }
    }
    struct PutBack {      // (also when there is no memory for the words of a trap, and run_call ends with an exception)
        EwRun& r;
        bool done = false;
        void now() {
            if (!r.draw_block.empty()) std::memcpy(block(r), r.draw_block.data(), r.draw_block.size());
            for (const auto& s : r.draw_spans) std::memcpy(s.p, r.draw_bytes.data() + s.off, s.len);
            done = true;
        }
        ~PutBack() { if (!done && !faults().draw_half_back) now(); }
    } back{r};
    const CallOutcome o = run_call(r, r.read->draw_slot, EW_IN_DRAW, int64_t(r.limits.work_draw));
    back.now();
    r.units_last = uint32_t(std::min<uint64_t>(o.used, UINT32_MAX));
    if (o.trapped) {
        r.list.clear();
        r.cut = 0;
        r.in_draw_trap = true;
        Diag one;
        one.add("draw", o.loc.line, o.loc.col, o.message);
        r.draw_line = one.text;
        return 1;
    }
    return 0;
}

}  // namespace ember::window

// ---- C interface pieces that belong here --------------------------------------------------------------------------------------
EW_API const uint16_t* ew_font(void) { return ember::window::kFont3x5; }

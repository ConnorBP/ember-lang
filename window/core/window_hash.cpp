// window_hash.cpp - the state hash (header, "the state hash"; plan 2.4): FNV-1a 64 over the values of the globals by type, never by memory.
// No address, no byte between fields, one pattern for every NaN, lists and maps by content. The walk of the types is made once, at the start.
#include "window_internal.hpp"

#include <functional>

namespace ember::window {

#ifdef EW_TEST_FAULTS
static bool skip_last_field() { return faults().hash_skip_last_field; }
#else
static constexpr bool skip_last_field() { return false; }
#endif

struct Hashing {
    struct Entry { uint32_t off; const Type* ty; };
    std::vector<Entry> globals;
    std::unordered_map<std::string, bool> plain_structs;      // structures whose bytes are their fields and nothing else, worked out before the first run: runs only read
    uint64_t count = 0;
};

namespace {

struct H {
    uint64_t h = kHashStart;
    void b(const void* p, size_t n) {
        const uint8_t* q = static_cast<const uint8_t*>(p);
        uint64_t x = h;
        for (size_t i = 0; i < n; ++i) { x ^= q[i]; x *= kHashFactor; }
        h = x;
    }
    void u8(uint8_t v) { b(&v, 1); }
    void u32(uint32_t v) { uint8_t t[4]; for (int i = 0; i < 4; ++i) t[i] = uint8_t(v >> (8 * i)); b(t, 4); }
    void u64(uint64_t v) { uint8_t t[8]; for (int i = 0; i < 8; ++i) t[i] = uint8_t(v >> (8 * i)); b(t, 8); }
    void i64(int64_t v) { u64(uint64_t(v)); }
};

// How many values may lie inside one another in a global: more than the language's 256 structures, and little enough for the stack of any JavaScript engine.
constexpr int kDeepestType = 512;

size_t bytes_of(const StructLayoutTable& layouts, const Type* t) {
    if (!t) return 0;
    if (!t->is_slice && !t->is_lambda && t->array_len == 0 && t->struct_name.empty()) return t->byte_size();
    return global_value_bytes(t, &layouts);
}

// Whether the bytes of a value are all there is to hash. `known` has the structures; when they are being worked out (`find`), the ones that are met.
bool is_plain(const StructLayoutTable& layouts, std::unordered_map<std::string, bool>* find, const std::unordered_map<std::string, bool>& known, const Type* t, int d = 0) {
    if (!t || d > 64) return false;
    if (t->is_slice || t->is_lambda || t->is_gc_ref) return false;
    if (t->array_len > 0) return is_plain(layouts, find, known, t->elem.get(), d + 1);
    if (!t->struct_name.empty() && t->prim == Prim::Void) {
        if (tc::is_growable(t)) return false;
        auto m = known.find(t->struct_name);
        if (m != known.end()) return m->second;
        if (!find) return false;                      // (then field by field: the same bytes)
        (*find)[t->struct_name] = false;              // a cycle answers false while it is asked
        auto it = layouts.find(t->struct_name);
        bool ok = it != layouts.end() && !it->second.is_payload_enum;
        if (ok) {
            size_t sum = 0;
            for (const auto& fn : it->second.field_names) {
                auto f = it->second.fields.find(fn);
                if (f == it->second.fields.end() || !is_plain(layouts, find, known, f->second.ty, d + 1)) { ok = false; break; }
                sum += bytes_of(layouts, f->second.ty);
            }
            ok = ok && sum == size_t(it->second.size);
        }
        (*find)[t->struct_name] = ok;
        return ok;
    }
    if (t->prim == Prim::F32 || t->prim == Prim::F64) return false;
    if (t->prim == Prim::Bool && t->enum_name.empty()) return false;
    return true;
}

struct Walk {
    const EwRun& r;
    const Reading& g;
    const Hashing& hs;
    H h;
    const uint8_t* at;      // the globals block
    int depth = 0;

    size_t size_of(const Type* t) const { return bytes_of(g.layouts, t); }
    bool plain(const Type* t) const { return is_plain(g.layouts, nullptr, hs.plain_structs, t); }

    // the text at [start, end) of the letters of a map
    void letters(const uint8_t* e, const uint8_t* l, int64_t cap) {
        uint32_t a, z;
        std::memcpy(&a, e, 4); std::memcpy(&z, e + 4, 4);
        const int64_t len = (z >= a && int64_t(z) <= cap) ? int64_t(z) - int64_t(a) : 0;
        h.i64(len);
        if (len > 0 && l) h.b(l + a, size_t(len));
    }

    void place(const uint8_t* p, const Type* t) {
        ListStore::View v;
        const uint32_t off = uint32_t(p - at);
        if (!r.lists || !r.lists->view(off, &v)) { h.i64(0); return; }
        auto it = g.layouts.find(t->struct_name);
        const Type *kt = nullptr, *vt = nullptr;
        if (it != g.layouts.end()) {
            auto core = it->second.fields.find("s");
            if (core != it->second.fields.end() && core->second.ty && core->second.ty->elem) {
                auto cit = g.layouts.find(core->second.ty->elem->struct_name);
                if (cit != g.layouts.end()) {
                    auto vf = cit->second.fields.find("v");
                    if (vf != cit->second.fields.end() && vf->second.ty && vf->second.ty->elem) vt = vf->second.ty->elem.get();
                    auto kf = cit->second.fields.find("k");
                    if (kf != cit->second.fields.end() && kf->second.ty && kf->second.ty->elem) kt = kf->second.ty->elem.get();
                }
            }
        }
        h.i64(v.len);
        for (int64_t i = 0; i < v.len; ++i) {
            if (v.ksz) {
                if (v.text & 1) letters(v.keys + i * v.ksz, v.letters, v.letters_len);
                else if (kt) val(kt, v.keys + i * v.ksz, false);
                else h.b(v.keys + i * v.ksz, v.ksz);
            }
            if (v.text & 2) letters(v.values + i * v.esz, v.letters, v.letters_len);
            else if (vt) val(vt, v.values + i * v.esz, false);
            else h.b(v.values + i * v.esz, v.esz);
        }
    }

    void val(const Type* t, const uint8_t* p, bool top) {
        if (!t || depth > (faults().hash_shallow ? 96 : kDeepestType)) return;     // (no such type gets here: types_too_deep refuses the game)
        ++depth;
        walk(t, p, top);
        --depth;
    }

    void walk(const Type* t, const uint8_t* p, bool top) {
        if (t->is_gc_ref || t->is_lambda) { h.b(p, size_of(t)); return; }
        if (tc::is_growable(t)) return place(p, t);
        if (t->array_len > 0) {
            if (plain(t)) { h.b(p, size_of(t)); return; }
            const size_t w = size_of(t->elem.get());
            for (uint32_t i = 0; i < t->array_len; ++i) val(t->elem.get(), p + size_t(i) * w, false);
            return;
        }
        if (t->is_slice) {
            uint64_t word; int64_t len;
            std::memcpy(&word, p, 8); std::memcpy(&len, p + 8, 8);
            const size_t esz = size_of(t->elem.get());
            const uint64_t rel = top ? word : word - uint64_t(r.base);
            const uint64_t total = r.store.size();
            const bool inside = len >= 0 && esz > 0 && rel <= total && uint64_t(len) <= (total - rel) / esz && !(len == 0 && !top && rel > total);
            h.u64(inside ? rel : ~uint64_t(0));
            h.i64(len);
            if (inside) for (int64_t i = 0; i < len; ++i) val(t->elem.get(), at + rel + size_t(i) * esz, false);
            return;
        }
        if (!t->struct_name.empty() && t->prim == Prim::Void) {
            auto it = g.layouts.find(t->struct_name);
            if (it == g.layouts.end()) { h.b(p, size_of(t)); return; }
            const StructLayout& L = it->second;
            if (L.is_payload_enum) {
                uint64_t tag = 0;
                std::memcpy(&tag, p, size_t(std::min<int32_t>(L.tag_size, 8)));
                h.b(p, size_t(L.tag_size));
                for (const auto& v : L.variants)
                    if (uint64_t(v.tag) == tag) {
                        for (const auto& f : v.fields) val(f.ty, p + L.payload_off + f.rel_offset, false);
                        break;
                    }
                return;
            }
            if (plain(t)) { h.b(p, size_t(L.size)); return; }
            size_t left = L.field_names.size();
            for (const auto& fn : L.field_names) {
                if (--left == 0 && skip_last_field()) break;
                auto f = L.fields.find(fn);
                if (f == L.fields.end() || f->second.offset < 0) continue;
                val(f->second.ty, p + f->second.offset, false);
            }
            return;
        }
        if (t->prim == Prim::F64 && t->struct_name.empty()) {
            double d; std::memcpy(&d, p, 8);
            if (d != d) h.u64(0x7ff8000000000000ull); else h.b(p, 8);
            return;
        }
        if (t->prim == Prim::F32 && t->struct_name.empty()) {
            float f; std::memcpy(&f, p, 4);
            if (f != f) h.u32(0x7fc00000u); else h.b(p, 4);
            return;
        }
        if (t->prim == Prim::Bool && t->enum_name.empty()) { h.u8(p[0] ? 1 : 0); return; }
        h.b(p, size_of(t));
    }
};

}  // namespace

// A type nested deeper than the walk goes would have a part that the hash does not see, and two different states would look the same. Such a game is refused.
bool types_too_deep(const Reading& game, std::string* name) {
    std::unordered_map<std::string, int> known;      // a structure -> how deep it is
    std::function<int(const Type*, int)> deep = [&](const Type* t, int at) -> int {
        if (!t || at > kDeepestType) return 1;
        if (t->elem) return 1 + deep(t->elem.get(), at + 1);
        if (t->struct_name.empty() || t->prim != Prim::Void) return 1;
        const auto k = known.find(t->struct_name);
        if (k != known.end()) return k->second;
        const auto it = game.layouts.find(t->struct_name);
        if (it == game.layouts.end()) return 1;
        int most = 0;
        for (const auto& f : it->second.fields) most = std::max(most, deep(f.second.ty, at + 1));
        for (const auto& v : it->second.variants) for (const auto& f : v.fields) most = std::max(most, deep(f.ty, at + 1));
        return known[t->struct_name] = most + 1;
    };
    for (const auto& g : game.prog.globals)
        if (!g.is_const && deep(g.ty.get(), 0) > kDeepestType) { if (name) *name = g.name; return true; }
    return false;
}

std::shared_ptr<const Hashing> make_hashing(const Reading& game) {
    auto hs = std::make_shared<Hashing>();
    for (const auto& g : game.prog.globals) {
        if (g.is_const) continue;
        const auto o = game.gb.offsets.find(g.key());
        if (o == game.gb.offsets.end()) continue;
        hs->globals.push_back({o->second, g.ty.get()});
    }
    hs->count = hs->globals.size();
    for (const auto& s : game.layouts) {
        Type t;
        t.prim = Prim::Void;
        t.struct_name = s.first;
        is_plain(game.layouts, &hs->plain_structs, hs->plain_structs, &t);
    }
    return hs;
}

uint64_t compute_state_hash(const EwRun& r) {
    if (!r.read) return 0;
    const Hashing& hashing = *r.read->hashing;
    Walk w{r, *r.read, hashing, H{}, block(const_cast<EwRun&>(r))};
    w.h.b("EWS1", 4);
    w.h.u32(r.steps);
    w.h.u8(r.finished ? 1 : 0);
    w.h.u32(uint32_t(r.finished ? r.finish_reason : 0));
    w.h.u64(r.rng_rules);
    for (int i = 0; i < kResultSlots; ++i) w.h.i64(r.results[i]);
    w.h.u32(uint32_t(r.view_w)); w.h.u32(uint32_t(r.view_h)); w.h.u32(uint32_t(r.view_mode));
    uint8_t in[sizeof(EwInput)];
    std::memcpy(in, &r.in_now, sizeof in);
    w.h.b(in, sizeof in);
    w.h.u32(uint32_t(hashing.count));
    for (const auto& g : hashing.globals) w.val(g.ty, w.at + g.off, true);
    if (!r.params.empty() && !faults().hash_no_params) {
        w.h.u32(uint32_t(r.params.size()));
        for (const int64_t v : r.params) w.h.i64(v);
    }
    return w.h.h;
}

}  // namespace ember::window

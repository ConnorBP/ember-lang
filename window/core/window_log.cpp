// window_log.cpp - the input log (header, "the log, version 2") and replay. Plan 2.5: one way to write a run, two passes over a log, the
// first of which allocates nothing and is bounded by the bytes of the log alone. window/tests/contract/reference.mjs is the second implementation.
#include "window_internal.hpp"

namespace ember::window {

InCode code_of(const EwInput& in) {
    InCode c;
    std::memcpy(c.keys, in.keys, sizeof c.keys);
    c.x = in.mouse_x; c.y = in.mouse_y; c.buttons = in.buttons; c.flags = in.flags; c.wheel = in.wheel;
    return c;
}
EwInput input_of(const InCode& c) {
    EwInput in{};
    std::memcpy(in.keys, c.keys, sizeof in.keys);
    in.mouse_x = int16_t(c.x); in.mouse_y = int16_t(c.y); in.buttons = c.buttons; in.flags = c.flags; in.wheel = c.wheel;
    return in;
}
static bool same(const InCode& a, const InCode& b) {
    return a.x == b.x && a.y == b.y && a.buttons == b.buttons && a.flags == b.flags && a.wheel == b.wheel && std::memcmp(a.keys, b.keys, sizeof a.keys) == 0;
}
static void put_var(std::vector<uint8_t>& out, uint64_t v) {
    while (v > 127) { out.push_back(uint8_t((v & 127) | 128)); v >>= 7; }
    out.push_back(uint8_t(v));
}
static size_t var_len(uint64_t v) { size_t n = 1; while (v > 127) { ++n; v >>= 7; } return n; }
static uint64_t zigzag(int64_t d) { return d >= 0 ? uint64_t(2 * d) : uint64_t(-2 * d - 1); }
static size_t repeat_len(uint64_t n) { return n == 0 ? 0 : n <= 127 ? 1 : 1 + var_len(n - 128); }
static void put_repeat(std::vector<uint8_t>& out, uint64_t n) {
    if (n > 127) { out.push_back(255); put_var(out, n - 128); }
    else if (n) out.push_back(uint8_t(128 | (n - 1)));
}
static bool bit(const uint32_t* k, int i) { return (k[i >> 5] >> (i & 31)) & 1u; }

// the bytes of one record that is not a repeat, against the one before
static void put_record(std::vector<uint8_t>& out, const InCode& cur, const InCode& prev) {
    const size_t at = out.size();
    out.push_back(0);
    uint8_t op = 0;
    if (cur.x != prev.x || cur.y != prev.y) { op |= kLogMouse; put_var(out, zigzag(int64_t(cur.x) - prev.x)); put_var(out, zigzag(int64_t(cur.y) - prev.y)); }
    uint8_t changed[128]; int n = 0;
    for (int k = 0; k < 128; ++k) if (bit(cur.keys, k) != bit(prev.keys, k)) changed[n++] = uint8_t(k);
    if (n) { op |= kLogKeys; out.push_back(uint8_t(n)); out.insert(out.end(), changed, changed + n); }
    if (cur.buttons != prev.buttons) { op |= kLogButtons; out.push_back(cur.buttons); }
    if (cur.flags != prev.flags) { op |= kLogFlags; out.push_back(cur.flags); }
    if (cur.wheel != prev.wheel) { op |= kLogWheel; out.push_back(uint8_t(cur.wheel)); }
    out[at] = op;
}
static size_t record_len(const InCode& cur, const InCode& prev) {
    std::vector<uint8_t> t;
    put_record(t, cur, prev);
    return t.size();
}

void log_record_step(EwRun& r, const EwInput& in) {
    const InCode cur = code_of(in);
    if (same(cur, r.log_prev)) { ++r.log_repeat; return; }
    put_repeat(r.body, r.log_repeat);
    r.log_repeat = 0;
    put_record(r.body, cur, r.log_prev);
    r.log_prev = cur;
}
uint64_t log_size_with(const EwRun& r, const EwInput& in) {
    const InCode cur = code_of(in);
    uint64_t size = kLogHead + kLogParamBytes * uint64_t(r.params.size()) + r.body.size();
    if (same(cur, r.log_prev)) return size + repeat_len(r.log_repeat + 1);
    return size + repeat_len(r.log_repeat) + record_len(cur, r.log_prev);
}

const uint8_t* engine_hash() { return const_cast<const uint8_t*>(ew_engine_hash()); }

static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; ++i) p[i] = uint8_t(v >> (8 * i)); }
static void put64(uint8_t* p, uint64_t v) { put32(p, uint32_t(v)); put32(p + 4, uint32_t(v >> 32)); }
void make_log_head(const EwRun& r, uint8_t* head, uint32_t steps, uint32_t body_bytes) {
    std::memset(head, 0, kLogHead);
    std::memcpy(head, "EWLG", 4);
    head[EW_L_VERSION] = kLogVersion;
    head[EW_L_FLAGS] = 0;
    head[EW_L_HEAD] = uint8_t(kLogHead); head[EW_L_HEAD + 1] = 0;
    put32(head + EW_L_STEPS, steps);
    put32(head + EW_L_BODY, body_bytes);
    put32(head + EW_L_SEED, r.seed);
    put32(head + EW_L_WORK_STEP, r.limits.work_step);
    put32(head + EW_L_WORK_ENTRY, r.limits.work_entry);
    put32(head + EW_L_DEPTH, r.limits.depth);
    const volatile uint8_t* eh = ew_engine_hash();
    for (int i = 0; i < 32; ++i) head[EW_L_ENGINE + i] = eh[i];
    std::memcpy(head + EW_L_SOURCE, r.source_sha, 32);
    put32(head + EW_L_PARAMS, uint32_t(r.params.size()));
}

const uint8_t* build_log(EwRun& r, uint32_t* len) {
    std::vector<uint8_t> body = r.body;
    put_repeat(body, r.log_repeat);
    r.log_out.assign(kLogHead + kLogParamBytes * r.params.size(), 0);
    make_log_head(r, r.log_out.data(), r.steps, uint32_t(body.size()));
    for (size_t i = 0; i < r.params.size(); ++i) put64(r.log_out.data() + kLogHead + kLogParamBytes * i, uint64_t(r.params[i]));
    r.log_out.insert(r.log_out.end(), body.begin(), body.end());
    *len = uint32_t(r.log_out.size());
    return r.log_out.data();
}

// ---- reading ---------------------------------------------------------------------------------------------------------------------
namespace {
struct Rd {
    const uint8_t* p;
    size_t at, end;
    int err = 0;   // an EwReason, 0 while all is well
    bool more() const { return at < end; }
    bool byte(uint8_t& b) { if (at >= end) { err = EW_R_CUT; return false; } b = p[at++]; return true; }
    // a LEB128 number of at most `most` bytes, without needless bytes
    bool num(int most, uint64_t& v) {
        v = 0;
        uint64_t m = 1;
        for (int i = 0; i < most; ++i) {
            uint8_t b;
            if (!byte(b)) return false;
            v += uint64_t(b & 127) * m;
            if (b < 128) { if (b == 0 && i) { err = EW_R_CODING; return false; } return true; }
            m *= 128;
        }
        err = EW_R_CODING;
        return false;
    }
};
inline int64_t unzig(uint64_t v) { return (v & 1) ? -int64_t((v + 1) / 2) : int64_t(v / 2); }
inline void flip(uint32_t* keys, int k) { keys[k >> 5] ^= 1u << (k & 31); }

// One step of the reader: the next thing in the body. Gives a repeat count (`repeat` > 0) or a changed record in `cur`; 0 at the end, else an EwReason.
struct Step { uint64_t repeat = 0; };
class Reader {
public:
    Reader(const uint8_t* body, size_t n, uint32_t steps) : rd{body, 0, n}, steps_(steps) {}
    InCode cur;
    uint64_t seen = 0;
    // 0 ok, 1 the end, or an EwReason. On 0: `repeat` says how many times the record before is played (0: `cur` is one new record).
    int next(uint64_t& repeat) {
        if (!rd.more()) return -1;
        uint8_t op;
        rd.byte(op);
        if (op & 128) {
            if (last_ && !faults().no_repeat_rule) return EW_R_CODING;
            uint64_t n;
            if (op == 255) { uint64_t v; if (!rd.num(5, v)) return rd.err; n = 128 + v; }
            else n = (op & 127) + 1;
            if (n > uint64_t(steps_) - seen) return EW_R_STEP_COUNT;
            seen += n; last_ = true; repeat = n;
            return 0;
        }
        if (op == 0 || op > 31) return EW_R_CODING;
        if (seen == steps_) return EW_R_STEP_COUNT;
        InCode c = cur;
        if (op & kLogMouse) {
            uint64_t a, b;
            if (!rd.num(3, a) || !rd.num(3, b)) return rd.err;
            const int64_t dx = unzig(a), dy = unzig(b);
            if (!dx && !dy) return EW_R_CODING;
            c.x += int32_t(dx); c.y += int32_t(dy);
            if (c.x > 32767 || c.x < -32767 || c.y > 32767 || c.y < -32767) return EW_R_RANGE;
        }
        if (op & kLogKeys) {
            uint8_t n;
            if (!rd.byte(n)) return rd.err;
            if (!n) return EW_R_CODING;
            int before = -1;
            for (int i = 0; i < n; ++i) {
                uint8_t k;
                if (!rd.byte(k)) return rd.err;
                if (int(k) <= before) return EW_R_CODING;
                if (!key_known(k)) return EW_R_RANGE;
                before = k;
                flip(c.keys, k);
            }
        }
        if (op & kLogButtons) {
            uint8_t b;
            if (!rd.byte(b)) return rd.err;
            if (b > 31) return EW_R_RANGE;
            if (b == c.buttons) return EW_R_CODING;
            c.buttons = b;
        }
        if (op & kLogFlags) {
            uint8_t b;
            if (!rd.byte(b)) return rd.err;
            if (b > 3) return EW_R_RANGE;
            if (b == c.flags) return EW_R_CODING;
            c.flags = b;
        }
        if (op & kLogWheel) {
            uint8_t b;
            if (!rd.byte(b)) return rd.err;
            if (int8_t(b) == -128) return EW_R_RANGE;
            if (int8_t(b) == c.wheel) return EW_R_CODING;
            c.wheel = int8_t(b);
        }
        cur = c; ++seen; last_ = false; repeat = 0;
        return 0;
    }
    int finish() const { return seen == steps_ ? 0 : EW_R_STEP_COUNT; }
private:
    Rd rd;
    uint32_t steps_;
    bool last_ = false;
};

uint32_t get32(const uint8_t* p) { return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24; }

int64_t get64(const uint8_t* p) { return int64_t(uint64_t(get32(p)) | uint64_t(get32(p + 4)) << 32); }

// the first checks, on the head and the params alone: the reason, or 0 (then the body begins behind as many params as the caller has given)
int check_head(const uint8_t* log, uint32_t n, const EwLimits& lim, uint32_t seed, const uint8_t sha[32], uint32_t flags, const Params& params) {
    if (n > lim.log_bytes) return EW_R_TOO_BIG;
    if (n < kLogHead) return EW_R_SHORT;
    if (std::memcmp(log, "EWLG", 4) != 0) return EW_R_MAGIC;
    if (log[EW_L_VERSION] != kLogVersion) return EW_R_VERSION;
    if (log[EW_L_FLAGS] != 0 || log[EW_L_HEAD] != kLogHead || log[EW_L_HEAD + 1] != 0) return EW_R_HEAD;
    if (kLogParamBytes * uint64_t(get32(log + EW_L_PARAMS)) + get32(log + EW_L_BODY) != n - kLogHead) return EW_R_LENGTH;
    if (get32(log + EW_L_STEPS) > lim.steps) return EW_R_STEP_LIMIT;
    if (get32(log + EW_L_WORK_STEP) != lim.work_step || get32(log + EW_L_WORK_ENTRY) != lim.work_entry || get32(log + EW_L_DEPTH) != lim.depth) return EW_R_LIMITS;
    if (!(flags & EW_ANY_ENGINE)) {
        const volatile uint8_t* eh = ew_engine_hash();
        for (int i = 0; i < 32; ++i) if (log[EW_L_ENGINE + i] != eh[i]) return EW_R_ENGINE;
    }
    if (get32(log + EW_L_SEED) != seed) return EW_R_SEED;
    if (std::memcmp(log + EW_L_SOURCE, sha, 32) != 0) return EW_R_SOURCE;
    if (faults().params_unseen) return 0;
    if (get32(log + EW_L_PARAMS) != params.n) return EW_R_PARAMS;
    for (uint32_t i = 0; i < params.n; ++i) if (get64(log + kLogHead + kLogParamBytes * i) != params.p[i]) return EW_R_PARAMS;
    return 0;
}
}  // namespace

EwRun* replay_log(const uint8_t* src, uint32_t len, uint32_t seed, const EwLimits* limits, const uint8_t* log, uint32_t log_len, uint32_t flags, const Params& params, const EwGame* game) {
    std::unique_ptr<EwRun> r(new (std::nothrow) EwRun);
    if (!r) return nullptr;
    r->game = game;
    try {
        r->limits = limits ? *limits : kDefaultLimits;
        r->seed = seed;
        r->flags = flags & EW_RECORD;       // a replay draws and sounds nothing
        r->source.assign(reinterpret_cast<const char*>(src), len);
        sha256(src, len, r->source_sha);
        std::string why;
        if (!limits_ok(r->limits, params, &why)) { r->diag.add("load", 0, 0, why); r->reason = EW_R_COMPILE; r->status = EW_NOT_STARTED; return r.release(); }
        r->params.assign(params.p, params.p + params.n);
        // pass 0: the head and the params
        if (const int e = check_head(log, log_len, r->limits, seed, r->source_sha, flags, params)) { r->reason = e; r->status = EW_NOT_STARTED; return r.release(); }
        const uint32_t steps = get32(log + EW_L_STEPS), before = kLogHead + kLogParamBytes * get32(log + EW_L_PARAMS), body_bytes = log_len - before;
        const uint8_t* const body = log + before;
        // pass 1: the whole body, nothing allocated, no number of the file sizes anything
        {
            Reader rd(body, body_bytes, steps);
            uint64_t rep;
            int e;
            while ((e = rd.next(rep)) == 0) {}
            if (e > 0) { r->reason = e; r->status = EW_NOT_STARTED; return r.release(); }
            if (const int f = rd.finish()) { r->reason = f; r->status = EW_NOT_STARTED; return r.release(); }
        }
        // the game, and @entry
        r->rng_rules = seed;
        r->rng_draw = uint64_t(seed) ^ kDrawStream;
        RunScope scope(r.get());
        bool ok = false;
        try {
            ok = compile_game(*r);
        } catch (const std::bad_alloc&) { throw; }
        catch (const std::exception& e) { r->diag.add("internal", 0, 0, std::string("the compiler stopped: ") + e.what()); }
        if (!ok) { r->reason = EW_R_COMPILE; r->status = EW_NOT_STARTED; return r.release(); }
        run_entry(*r);
        auto bad = [&](const EwRun& x) {
            if (x.status == EW_TRAPPED) return x.memory_trap ? int(EW_R_MEMORY) : int(EW_R_TRAP);
            if (x.status == EW_WORK_LIMIT) return int(EW_R_WORK);
            return 0;
        };
        if (const int e = bad(*r)) { r->reason = e; return r.release(); }
        // pass 2: a mouse outside the view (now that the view is known)
        if (r->view_mode == EW_VIEW_FIT) {
            Reader rd(body, body_bytes, steps);
            uint64_t rep;
            const int64_t lx = int64_t(r->view_w) * 4, ly = int64_t(r->view_h) * 4;
            while (rd.next(rep) == 0)
                if (rep == 0 && (rd.cur.x > lx || rd.cur.x < -lx || rd.cur.y > ly || rd.cur.y < -ly)) { r->reason = EW_R_RANGE; return r.release(); }
        }
        // pass 3: the steps
        Reader rd(body, body_bytes, steps);
        uint64_t rep;
        while (rd.next(rep) == 0) {
            const uint64_t times = rep ? rep : 1;
            for (uint64_t i = 0; i < times; ++i) {
                if (r->status == EW_FINISHED) { r->reason = EW_R_AFTER_FINISH; return r.release(); }
                r->in_next = input_of(rd.cur);
                play_step(*r);
                if (const int e = bad(*r)) { r->reason = e; return r.release(); }
            }
        }
        if (r->status != EW_FINISHED) { r->reason = EW_R_NOT_FINISHED; return r.release(); }
        r->reason = EW_OK;
        return r.release();
    } catch (const std::bad_alloc&) {
        return nullptr;
    }
}

}  // namespace ember::window

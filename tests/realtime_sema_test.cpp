// realtime_sema_test.cpp — unit tests for @realtime sema validation pass.
// Covers positive @realtime DAG helpers + preallocated globals/arrays and all
// 8 @realtime rejection classes (GC/alloc, I/O, threads/locks/yield, try/catch/
// throw, call_raw/exec-mem, unbounded recursion cycles, non-@realtime callees,
// indirect/lambda calls).
#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "lifecycle.hpp"
#include "ext_audio.hpp"
#include "ext_math.hpp"
#include "ext_array.hpp"
#include "ext_map.hpp"
#include "ext_string.hpp"
#include "ext_io.hpp"
#include "ext_gc.hpp"
#include "ext_sync.hpp"
#include "ext_thread.hpp"
#include "ext_coroutine.hpp"
#include "ext_call_raw.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace {

int g_pass = 0;
int g_fail = 0;

struct TestEnv {
    std::unordered_map<std::string, ember::NativeSig> natives;
    ember::OpOverloadTable overloads;

    TestEnv() {
        ember::ext_audio::register_natives(natives);
        ember::ext_math::register_natives(natives);
        ember::ext_array::register_natives(natives);
        ember::ext_map::register_natives(natives);
        ember::ext_string::register_natives(natives);
        ember::ext_string::register_overloads(overloads);
        ember::ext_io::register_natives(natives);
        ember::ext_gc::register_natives(natives);
        ember::ext_sync::register_natives(natives);
        ember::ext_thread::register_natives(natives);
        ember::ext_coroutine::register_natives(natives);
        ember::ext_call_raw::register_natives(natives);
    }
};

ember::SemaResult run_sema(const TestEnv& env, const std::string& src) {
    auto lex = ember::tokenize(src, "realtime_test.ember");
    if (!lex.ok) {
        ember::SemaResult r;
        r.ok = false;
        r.errors.push_back({"lex error: " + lex.error, 1, 1});
        return r;
    }
    auto parsed = ember::parse(std::move(lex.toks));
    if (!parsed.ok) {
        ember::SemaResult r;
        r.ok = false;
        r.errors.push_back({"parse error: " + parsed.error, 1, 1});
        return r;
    }
    auto slots = ember::assign_script_slots(parsed.program);
    auto layouts = ember::build_struct_layouts(parsed.program);
    return ember::sema(parsed.program, env.natives, slots,
                       ~uint32_t{0}, &env.overloads, &layouts);
}

void expect_ok(const TestEnv& env, const char* name, const std::string& src) {
    auto r = run_sema(env, src);
    if (r.ok) {
        std::printf("[PASS] %s\n", name);
        ++g_pass;
    } else {
        std::fprintf(stderr, "[FAIL] %s: expected ok, got %zu errors:\n",
                     name, r.errors.size());
        for (const auto& e : r.errors) {
            std::fprintf(stderr, "  line %u:%u: %s\n", e.line, e.col, e.msg.c_str());
        }
        ++g_fail;
    }
}

void expect_rt_reject(const TestEnv& env, const char* name, const std::string& src,
                      const char* required_substr) {
    auto r = run_sema(env, src);
    bool found = false;
    for (const auto& e : r.errors) {
        if (e.msg.find("@realtime violation:") != std::string::npos &&
            (!required_substr || e.msg.find(required_substr) != std::string::npos)) {
            found = true;
            break;
        }
    }
    if (!r.ok && found) {
        std::printf("[PASS] %s\n", name);
        ++g_pass;
    } else {
        std::fprintf(stderr, "[FAIL] %s: expected @realtime violation containing '%s', ok=%d, errors=%zu\n",
                     name, required_substr ? required_substr : "", r.ok ? 1 : 0, r.errors.size());
        for (const auto& e : r.errors) {
            std::fprintf(stderr, "  line %u:%u: %s\n", e.line, e.col, e.msg.c_str());
        }
        ++g_fail;
    }
}

} // namespace

int main() {
    TestEnv env;

    // --- Positive cases ---
    expect_ok(env, "pos_audio_math_globals", R"(
        global state_buf: f32[4] = [0.0, 0.0, 0.0, 0.0];
        global pos: i64 = 0;

        @realtime
        fn process_f32(ctx: i64, frames: i64) -> void {
            let sr: f32 = audio_get_sample_rate(ctx) as f32;
            let ev_n: i64 = audio_get_event_count(ctx);
            let mut i: i64 = 0;
            while (i < frames) {
                let x: f32 = audio_load_sample(ctx, 0, i);
                let y: f32 = sin(x) * cos(x) + state_buf[pos];
                state_buf[pos] = y;
                pos = (pos + 1) % 4;
                audio_store_sample(ctx, 0, i, y);
                i = i + 1;
            }
            if (ev_n < 0 || sr < 0.0) { return; }
        }

        @realtime
        fn process_f64(ctx: i64, frames: i64) -> void {
            let mut i: i64 = 0;
            while (i < frames) {
                let x: f64 = audio_load_sample_f64(ctx, 0, i);
                audio_store_sample_f64(ctx, 0, i, sin_f64(x));
                i = i + 1;
            }
        }
    )");

    expect_ok(env, "pos_realtime_dag_linear_and_diamond", R"(
        @realtime
        fn leaf(x: f32) -> f32 {
            return x * 0.5;
        }

        @realtime
        fn left_branch(x: f32) -> f32 {
            return leaf(x) + 0.1;
        }

        @realtime
        fn right_branch(x: f32) -> f32 {
            return leaf(x) - 0.1;
        }

        @realtime
        fn process_f32(ctx: i64, frames: i64) -> void {
            let mut i: i64 = 0;
            while (i < frames) {
                let x: f32 = audio_load_sample(ctx, 0, i);
                let y: f32 = left_branch(x) + right_branch(x);
                audio_store_sample(ctx, 0, i, y);
                i = i + 1;
            }
        }

        fn non_rt_caller() -> f32 {
            return leaf(2.0);
        }
    )");

    // --- Class 1: GC / heap allocations ---
    expect_rt_reject(env, "rej_gc_alloc", R"(
        @realtime
        fn bad() -> void {
            gc_alloc(64);
        }
    )", "GC/heap allocation");

    expect_rt_reject(env, "rej_array_new", R"(
        @realtime
        fn bad() -> i64 {
            let a = array_new(8, 16);
            return a;
        }
    )", "GC/heap allocation");

    expect_rt_reject(env, "rej_map_new", R"(
        @realtime
        fn bad() -> i64 {
            let m = map_new();
            return m;
        }
    )", "GC/heap allocation");

    expect_rt_reject(env, "rej_string_concat_overload", R"(
        @realtime
        fn bad(a: string, b: string) -> string {
            return a + b;
        }
    )", "operator overload");

    expect_rt_reject(env, "rej_capturing_lambda", R"(
        @realtime
        fn bad(x: i64) -> void {
            let f = fn(y: i64) -> i64 { return x + y; };
            let _ = f;
        }
    )", "lambda");

    // --- Class 2: I/O operations ---
    expect_rt_reject(env, "rej_io_print", R"(
        @realtime
        fn bad() -> void {
            print("hello");
        }
    )", "I/O operation");

    expect_rt_reject(env, "rej_io_file", R"(
        @realtime
        fn bad() -> void {
            let _ = file_read_bytes("foo.txt");
        }
    )", "I/O operation");

    expect_rt_reject(env, "rej_io_path", R"(
        @realtime
        fn bad() -> void {
            let _ = path_exists("foo.txt");
        }
    )", "I/O operation");

    // --- Class 3: Threads / locks / synchronization / coroutines ---
    expect_rt_reject(env, "rej_thread_spawn", R"(
        fn worker(arg: i64) -> i64 { return arg; }
        @realtime
        fn bad() -> i64 {
            return thread_spawn(&worker, 0);
        }
    )", "thread or synchronization");

    expect_rt_reject(env, "rej_mutex_lock", R"(
        @realtime
        fn bad() -> void {
            mutex_lock(0);
        }
    )", "thread or synchronization");

    expect_rt_reject(env, "rej_coroutine_start", R"(
        fn gen() -> i64 { yield 1; return 0; }
        @realtime
        fn bad() -> i64 {
            return coroutine_start(&gen);
        }
    )", "thread or synchronization");

    expect_rt_reject(env, "rej_yield_stmt", R"(
        @realtime
        fn bad() -> i64 {
            yield 1;
            return 0;
        }
    )", "yield/coroutine");

    // --- Class 4: Exceptions ---
    expect_rt_reject(env, "rej_try_catch", R"(
        @realtime
        fn bad() -> void {
            try {
                let x: i64 = 1;
            } catch (e) {
                let y: i64 = e;
            }
        }
    )", "try/catch");

    expect_rt_reject(env, "rej_throw", R"(
        @realtime
        fn bad() -> void {
            throw 42;
        }
    )", "throw");

    // --- Class 5: call_raw / executable memory ---
    expect_rt_reject(env, "rej_call_raw", R"(
        @realtime
        fn bad(p: i64) -> i64 {
            return call_raw(p, 0);
        }
    )", "FFI/executable-memory");

    expect_rt_reject(env, "rej_make_executable", R"(
        @realtime
        fn bad(buf: i64) -> i64 {
            return make_executable(buf);
        }
    )", "FFI/executable-memory");

    // --- Class 6: Unbounded recursion (call-graph cycles) ---
    expect_rt_reject(env, "rej_direct_recursion", R"(
        @realtime
        fn self_rec(n: i64) -> i64 {
            if (n <= 0) { return 0; }
            return self_rec(n - 1);
        }
    )", "unbounded recursion");

    expect_rt_reject(env, "rej_mutual_recursion", R"(
        @realtime
        fn ping(n: i64) -> i64 {
            if (n <= 0) { return 0; }
            return pong(n - 1);
        }

        @realtime
        fn pong(n: i64) -> i64 {
            if (n <= 0) { return 0; }
            return ping(n - 1);
        }
    )", "unbounded recursion");

    expect_rt_reject(env, "rej_three_cycle_recursion", R"(
        @realtime
        fn a(n: i64) -> i64 { return b(n); }
        @realtime
        fn b(n: i64) -> i64 { return c(n); }
        @realtime
        fn c(n: i64) -> i64 { if (n <= 0) { return 0; } return a(n - 1); }
    )", "unbounded recursion");

    // --- Class 7: Non-@realtime script callee ---
    expect_rt_reject(env, "rej_non_rt_callee", R"(
        fn normal_helper(x: f32) -> f32 {
            return x * 2.0;
        }

        @realtime
        fn process_f32(x: f32) -> f32 {
            return normal_helper(x);
        }
    )", "non-@realtime");

    // --- Class 8: Indirect call ---
    expect_rt_reject(env, "rej_indirect_call", R"(
        @realtime
        fn helper(x: i64) -> i64 { return x + 1; }

        @realtime
        fn bad(x: i64) -> i64 {
            let f: fn(i64) -> i64 = &helper;
            return f(x);
        }
    )", "indirect or cross-module");

    std::printf("\nrealtime_sema_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}

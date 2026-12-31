// broken_run - run generated broken container programs through tokenize + parse + sema
// in one process, checking for zero crashes and zero internal hidden-global leaks (`__tc$L`).
//
//   broken_run [--quiet] [--verbose] FILE...
//
// FILE holds one program or many, each started by a line "//@@ NAME"
// (tests/hostile/gen_broken.py writes such files).
#include "lexer.hpp"
#include "parser.hpp"
#include "sema.hpp"
#include "list_store.hpp"
#include "lifecycle.hpp"
#include "safety.hpp"

#include "ext_vec.hpp"
#include "ext_quat.hpp"
#include "ext_mat.hpp"
#include "ext_string.hpp"
#include "ext_array.hpp"
#include "ext_math.hpp"
#include "ext_io.hpp"
#include "ext_gc.hpp"
#include "ext_coroutine.hpp"
#include "ext_thread.hpp"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace {

struct Program {
    std::string name, src;
};

bool read_all(const char* path, std::string* out) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out->append(buf, n);
    std::fclose(f);
    return true;
}

void split_programs(const std::string& text, const std::string& dflt, std::vector<Program>* out) {
    size_t i = 0;
    Program cur;
    bool have = false;
    while (i <= text.size()) {
        size_t e = text.find('\n', i);
        const bool last = e == std::string::npos;
        if (last) e = text.size();
        const std::string line = text.substr(i, e - i);
        if (line.rfind("//@@ ", 0) == 0) {
            if (have) out->push_back(cur);
            cur = Program{line.substr(5), ""};
            have = true;
        } else {
            if (!have) { cur = Program{dflt, ""}; have = true; }
            cur.src += line;
            if (!last) cur.src += '\n';
        }
        if (last) break;
        i = e + 1;
    }
    if (have && !cur.src.empty()) out->push_back(cur);
}

bool has_internal_leak(const std::string& msg) {
    return msg.find("__tc$L") != std::string::npos;
}

struct Env {
    std::unordered_map<std::string, ember::NativeSig> natives;
    ember::OpOverloadTable overloads;

    Env() {
        ember::ext_vec::register_natives(natives);
        ember::ext_quat::register_natives(natives);
        ember::ext_mat::register_natives(natives);
        ember::ext_string::register_natives(natives);
        ember::ext_array::register_natives(natives);
        ember::ext_math::register_natives(natives);
        ember::ext_io::register_natives(natives, /*console_free=*/true);
        ember::ext_gc::register_natives(natives);
        ember::register_list_natives(natives);
        ember::ext_coroutine::register_natives(natives);
        ember::ext_thread::register_natives(natives);

        ember::ext_vec::register_overloads(overloads);
        ember::ext_quat::register_overloads(overloads);
        ember::ext_mat::register_overloads(overloads);
        ember::ext_string::register_overloads(overloads);
    }
};

struct Stats {
    int total = 0;
    int lex_err = 0;
    int parse_err = 0;
    int sema_err = 0;
    int sema_exc = 0;
    int ok = 0;
    int leaks = 0;
};

void run_one(const Env& env, const Program& p, bool verbose, Stats* st) {
    ++st->total;
    auto check_msg = [&](const char* stage, const std::string& msg) {
        if (has_internal_leak(msg)) {
            ++st->leaks;
            std::fprintf(stderr, "LEAK %s (%s): %s\n", p.name.c_str(), stage, msg.c_str());
        }
    };

    auto lr = ember::tokenize(p.src, p.name.c_str());
    if (!lr.ok) {
        ++st->lex_err;
        check_msg("lex", lr.error);
        if (verbose) std::printf("LEX   %s: %s\n", p.name.c_str(), lr.error.c_str());
        return;
    }

    auto pr = ember::parse(std::move(lr.toks));
    if (!pr.ok) {
        ++st->parse_err;
        check_msg("parse", pr.error);
        for (const auto& e : pr.errors) check_msg("parse", e.msg);
        if (verbose) std::printf("PARSE %s: %s\n", p.name.c_str(), pr.error.c_str());
        return;
    }

    std::unordered_map<std::string, int> slots = ember::assign_script_slots(pr.program);
    auto struct_layouts = ember::build_struct_layouts(pr.program);
    pr.program.string_xor_key = 0xA5;

    try {
        auto sr = ember::sema(pr.program, env.natives, slots, 0, &env.overloads, &struct_layouts);
        if (!sr.ok) {
            ++st->sema_err;
            for (const auto& e : sr.errors) check_msg("sema", e.msg);
            if (verbose) {
                std::printf("SEMA  %s (%zu): %s\n", p.name.c_str(), sr.errors.size(),
                            sr.errors.empty() ? "?" : sr.errors[0].msg.c_str());
            }
            return;
        }
    } catch (const ember::safety::DepthLimitExceeded& e) {
        ++st->sema_exc;
        check_msg("sema-depth", e.what());
        if (verbose) std::printf("DEPTH %s: %s\n", p.name.c_str(), e.what());
        return;
    } catch (const std::exception& e) {
        ++st->sema_exc;
        check_msg("sema-exc", e.what());
        if (verbose) std::printf("EXC   %s: %s\n", p.name.c_str(), e.what());
        return;
    }

    ++st->ok;
    if (verbose) std::printf("OK    %s\n", p.name.c_str());
}

}  // namespace

int main(int argc, char** argv) {
    bool quiet = false;
    bool verbose = false;
    std::vector<const char*> files;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--quiet") == 0) quiet = true;
        else if (std::strcmp(argv[i], "--verbose") == 0) verbose = true;
        else if (argv[i][0] == '-') {
            std::fprintf(stderr, "usage: broken_run [--quiet] [--verbose] FILE...\n");
            return 2;
        } else {
            files.push_back(argv[i]);
        }
    }
    if (files.empty()) {
        std::fprintf(stderr, "usage: broken_run [--quiet] [--verbose] FILE...\n");
        return 2;
    }

    std::vector<Program> programs;
    for (const char* path : files) {
        std::string text;
        if (!read_all(path, &text)) {
            std::fprintf(stderr, "broken_run: cannot read %s\n", path);
            return 2;
        }
        split_programs(text, path, &programs);
    }
    if (programs.empty()) {
        std::fprintf(stderr, "broken_run: no programs found\n");
        return 1;
    }

    Env env;
    Stats st;
    const auto t0 = std::chrono::steady_clock::now();
    for (const auto& p : programs) {
        run_one(env, p, verbose && !quiet, &st);
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0).count();

    std::printf("broken_run: %d programs (%d lex, %d parse, %d sema, %d exc, %d ok, %d leaks) in %lld ms\n",
                st.total, st.lex_err, st.parse_err, st.sema_err, st.sema_exc, st.ok, st.leaks,
                static_cast<long long>(ms));

    if (st.sema_err == 0) {
        std::fprintf(stderr, "broken_run: expected broken programs to reach sema and produce diagnostics\n");
        return 1;
    }
    return st.leaks == 0 ? 0 : 1;
}

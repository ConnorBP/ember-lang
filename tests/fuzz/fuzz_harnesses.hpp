// fuzz_harnesses.hpp - the uniquely named fuzz entry points (TC90/F106).
//
// Each harness file defines ONE real entry point with a unique name, plus a
// thin `LLVMFuzzerTestOneInput` wrapper for its libFuzzer target. The wrapper
// is compiled out with EMBER_FUZZ_NO_LIBFUZZER_ENTRY, so fuzz_batch_driver can
// link every harness into one executable and call the SAME code libFuzzer
// runs (it used to carry hand-copied harness bodies that drifted: its .em
// loader copy had no EmV6HostCaps, so every V6 module was rejected up front).
//
// Every entry point must return 0 for any input: a clean load / clean
// diagnostic is success; a crash, abort, sanitizer report or an exception
// escaping the entry point is the bug.
#pragma once

#include <cstddef>
#include <cstdint>

// .em binary module loader (load_em_bytes) under identity-V6, keyed-V6,
// signed-only and context-register-guard policies. tests/fuzz/fuzz_em_loader.cpp
int ember_fuzz_em_loader_one(const uint8_t* data, size_t size);

// Lexer + parser. tests/fuzz/fuzz_lexer.cpp
int ember_fuzz_lexer_one(const uint8_t* data, size_t size);

// Whole compile front end + back end, NO execution: lex, parse, sema (with the
// string/array/math natives), host globals layout, then compile_func for every
// function (lowering + the host backend's emitter), on a small-stack thread so
// a recursion bound that only holds on an 8 MiB main stack is a crash here.
// tests/fuzz/fuzz_compile.cpp
int ember_fuzz_compile_one(const uint8_t* data, size_t size);

// How many functions ember_fuzz_compile_one has emitted (non-empty bytes) so
// far in this process: fuzz_batch_driver reports it, and its --min-emitted
// guard fails a replay whose setup is broken (e.g. every input refused at
// sema) instead of passing vacuously.
long ember_fuzz_compile_fns_emitted();

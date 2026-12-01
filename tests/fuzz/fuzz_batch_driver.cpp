// fuzz_batch_driver.cpp — corpus replay for the fuzz harnesses (every OS).
//
// libFuzzer (-fsanitize=fuzzer) is not supported on Windows/MinGW (confirmed
// empirically — see docs/planning/plan_AUDIT_TOOLING.md), and the ctest gate
// should not need it anywhere. This driver is a poor-man's fuzzer: it reads
// every regular file in one or more corpus directories, feeds each to the
// SAME harness entry points the libFuzzer targets run, and reports any input
// that throws out of a harness. It does no coverage-guided mutation (that is
// the Linux CI `fuzzer` job); it replays seeds and crash reproducers (TC90/
// F106: it used to carry hand-copied harness bodies, and its .em loader copy
// had drifted - no EmV6HostCaps, so every V6 module was rejected up front).
//
// The harness sources are linked in with EMBER_FUZZ_NO_LIBFUZZER_ENTRY, which
// compiles out their LLVMFuzzerTestOneInput wrappers (see fuzz_harnesses.hpp):
//   ember_fuzz_em_loader_one   tests/fuzz/fuzz_em_loader.cpp
//   ember_fuzz_lexer_one       tests/fuzz/fuzz_lexer.cpp
//   ember_fuzz_compile_one     tests/fuzz/fuzz_compile.cpp (compile, no exec)
// A real crash (segfault, abort, sanitizer report) kills this process, which
// ctest reports as a failure; the driver prints each file name before feeding
// it (with --verbose) so the culprit is the last name printed.
//
// Usage: fuzz_batch_driver [--verbose] [--min-files N] [--min-emitted N] <corpus_dir>...
//   --min-files N    fail unless at least N files were fed in total (guards a
//                    ctest whose seed directory silently came out empty).
//   --min-emitted N  fail unless the compile harness emitted code for at
//                    least N functions (guards a harness whose setup refuses
//                    every input, which would pass vacuously).
#include "fuzz_harnesses.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

struct Harness {
    const char* name;
    int (*entry)(const uint8_t*, size_t);
};

const Harness kHarnesses[] = {
    {"em_loader", &ember_fuzz_em_loader_one},
    {"lexer",     &ember_fuzz_lexer_one},
    {"compile",   &ember_fuzz_compile_one},
};

}  // namespace

int main(int argc, char** argv) {
    bool verbose = false;
    long min_files = 0, min_emitted = 0;
    std::vector<std::filesystem::path> dirs;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--verbose") { verbose = true; continue; }
        if (a == "--min-files" && i + 1 < argc) { min_files = std::strtol(argv[++i], nullptr, 10); continue; }
        if (a == "--min-emitted" && i + 1 < argc) { min_emitted = std::strtol(argv[++i], nullptr, 10); continue; }
        dirs.emplace_back(a);
    }
    if (dirs.empty()) {
        std::fprintf(stderr, "usage: fuzz_batch_driver [--verbose] [--min-files N] [--min-emitted N] <corpus_dir>...\n");
        std::fprintf(stderr, "  Feeds every file in each <corpus_dir> to every fuzz harness.\n");
        return 2;
    }

    int tested = 0, crashed = 0;
    for (const auto& corpus : dirs) {
        std::error_code ec;
        if (!std::filesystem::is_directory(corpus, ec)) {
            std::fprintf(stderr, "corpus directory not found: %s\n", corpus.string().c_str());
            return 2;
        }
        // Sorted, so a failing run is reproducible file-for-file.
        std::vector<std::filesystem::path> files;
        for (auto& entry : std::filesystem::directory_iterator(corpus, ec))
            if (entry.is_regular_file()) files.push_back(entry.path());
        std::sort(files.begin(), files.end());

        for (const auto& path : files) {
            std::ifstream f(path, std::ios::binary);
            if (!f) continue;
            std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)),
                                      std::istreambuf_iterator<char>());
            tested++;
            for (const Harness& h : kHarnesses) {
                if (verbose) {
                    std::fprintf(stderr, "feed %s <- %s\n", h.name, path.string().c_str());
                    std::fflush(stderr);
                }
                try {
                    h.entry(data.data(), data.size());
                } catch (const std::exception& e) {
                    std::fprintf(stderr, "CRASH (%s) on %s: uncaught exception: %s\n",
                                 h.name, path.string().c_str(), e.what());
                    crashed++;
                } catch (...) {
                    std::fprintf(stderr, "CRASH (%s) on %s: uncaught non-std exception\n",
                                 h.name, path.string().c_str());
                    crashed++;
                }
            }
        }
    }

    const long emitted = ember_fuzz_compile_fns_emitted();
    std::printf("\n%d files tested x %zu harnesses, %d crashes; compile harness emitted %ld function(s)\n",
                tested, sizeof(kHarnesses) / sizeof(kHarnesses[0]), crashed, emitted);
    if (tested < min_files) {
        std::printf("FAIL: only %d file(s) fed, expected at least %ld\n", tested, min_files);
        return 1;
    }
    if (emitted < min_emitted) {
        std::printf("FAIL: the compile harness emitted %ld function(s), expected at least %ld\n",
                    emitted, min_emitted);
        return 1;
    }
    return crashed > 0 ? 1 : 0;
}

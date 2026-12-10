// import_diff_harness <entry-file>
// Prints the result of the compiler's own resolve_imports (src/import.cpp) for one entry file, the way the
// ember CLI calls it (examples/ember_cli.cpp: the entry is put in `seen` first). On an import error it prints
// "ERROR: <message>" and exits 1. Used only by the differential check of console/tests/cart_bundle_test.cjs;
// build and run commands are in that file's header.
#include "import.hpp"
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>

int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: import_diff_harness <entry-file>\n"); return 2; }
    namespace fs = std::filesystem;
    std::ifstream f(argv[1], std::ios::binary);
    if (!f) { std::fprintf(stderr, "cannot read %s\n", argv[1]); return 2; }
    std::stringstream ss; ss << f.rdbuf();
    std::string raw = ss.str();
    const std::string base_dir = fs::path(argv[1]).parent_path().string();
    std::unordered_set<std::string> seen;
    try {
        seen.insert(fs::weakly_canonical(fs::path(argv[1])).string());
        const std::string out = ember::resolve_imports(raw, base_dir, seen);
        std::fwrite(out.data(), 1, out.size(), stdout);
    } catch (const std::exception& e) {
        std::printf("ERROR: %s", e.what());
        return 1;
    }
    return 0;
}

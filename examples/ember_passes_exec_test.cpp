// ember_passes_exec_test.cpp — end-to-end execution gate for the IR-backend
// (--passes) path of the public CLI.
//
// Reproduces and permanently regress-guards the loop-carried accumulator defect
// that surfaced as valid_unroll.ember --passes dce returning 26 (the for-loop's
// loop-carried accumulator was dropped / the loop variable escaped its back
// edge) instead of 56. The root cause was in the Stage-3 frame-slot promotion
// consumed by emit_x64 (a promoted VReg reused across instructions was reloaded
// from its stale frame slot instead of the promoted callee-saved register);
// the fix lives in src/thin_emit.cpp load_int_vreg. This test pins the
// end-to-end behavior so a regression is reported as a CTest failure.
//
// Reusable CMake test driver: invoked as
//     ember_passes_exec_test <ember_cli> <source.ember> <expected_exit> <passes_spec>
//                            [<expected_trap_reason>]
// It shells out to `<ember_cli> run <source.ember> --fn main --passes <passes_spec>`
// and compares the process exit code to <expected_exit>. A wrong exit code
// (including a runtime-trap exit 70 from an infinite loop, or the wrong
// computed value) is reported as a CTest failure (this driver exits non-zero).
//
// TC21/F105: exit 70 alone does not say WHICH trap ended the run (a budget or
// depth trap also exits 70, and so does a script that returns 70), so an
// expected 70 also requires the child's trap report on stderr
// ("ember: RUNTIME TRAP: <detail> (<reason>)"):
//   * at least one RUNTIME TRAP line must be reported;
//   * every `// expect-trap: <substring>` line of the source file (the same
//     annotation `ember test` reads) must appear in those trap lines;
//   * so must the optional 5th argument, when given.
// Only the trap lines are searched, so script output cannot satisfy a reason.
//
// Modeled on em_cli_emit_test.cpp (the cross-process pattern + cmd.exe
// double-quote handling); the child runs through popen so its stderr can be
// read (stdout is discarded).

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>
#if !defined(_WIN32)
#include <sys/wait.h>   // WIFEXITED / WEXITSTATUS (POSIX pclose status decode)
#endif

#if defined(_WIN32)
#define EMBER_POPEN _popen
#define EMBER_PCLOSE _pclose
#else
#define EMBER_POPEN popen
#define EMBER_PCLOSE pclose
#endif

namespace {

// `// expect-trap: <substring>` lines of `path` (the `ember test` grammar:
// `//`, optional blanks, the key, then the blank-trimmed value).
std::vector<std::string> read_expect_traps(const char* path) {
    std::vector<std::string> out;
    std::ifstream in(path);
    std::string line;
    static const std::string key = "expect-trap:";
    while (std::getline(in, line)) {
        const size_t a = line.find_first_not_of(" \t");
        if (a == std::string::npos || line.compare(a, 2, "//") != 0) continue;
        const size_t k = line.find_first_not_of(" \t", a + 2);
        if (k == std::string::npos || line.compare(k, key.size(), key) != 0) continue;
        std::string v = line.substr(k + key.size());
        const size_t b = v.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        v = v.substr(b);
        const size_t e = v.find_last_not_of(" \t\r\n");
        v = v.substr(0, e + 1);
        if (!v.empty()) out.push_back(v);
    }
    return out;
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 5 && argc != 6) {
        std::fprintf(stderr,
                     "usage: ember_passes_exec_test <ember_cli> <source.ember> "
                     "<expected_exit> <passes_spec> [<expected_trap_reason>]\n");
        return 1;
    }

    const char* ember_cli = argv[1];
    const char* source = argv[2];
    int expected_exit = 0;
    {
        char* endp = nullptr;
        long v = std::strtol(argv[3], &endp, 10);
        if (endp == argv[3] || *endp != '\0') {
            std::fprintf(stderr, "ember_passes_exec_test: bad expected_exit '%s'\n", argv[3]);
            return 1;
        }
        expected_exit = int(v);
    }
    const char* passes_spec = argv[4];

    // The trap reasons an expected exit 70 must report (TC21).
    std::vector<std::string> reasons;
    if (expected_exit == 70) {
        reasons = read_expect_traps(source);
        if (argc == 6 && argv[5][0] != '\0') reasons.push_back(argv[5]);
    } else if (argc == 6 && argv[5][0] != '\0') {
        std::fprintf(stderr, "ember_passes_exec_test: a trap reason needs expected_exit 70\n");
        return 1;
    }

    // Build the shell command. The quoting is platform-specific: on Windows,
    // cmd.exe strips one enclosing quote pair before parsing a command whose
    // executable path is itself quoted, so the whole command is wrapped in an
    // extra "" pair (the same trick as em_cli_emit_test). On POSIX /bin/sh
    // that "" wrapping is harmful — it concatenates adjacent quoted strings +
    // swallows spaces into quotes, turning the command into one giant word —
    // so POSIX uses plain quoting ("ember_cli" run "source" --fn main
    // --passes spec). The passes spec contains no quotes; it is appended
    // unquoted so a spec may carry extra CLI flags. `2>&1 1>null` sends the
    // child's stderr into the pipe and discards its stdout (both shells
    // apply the redirections left to right).
#if defined(_WIN32)
    const std::string command = std::string("\"\"") + ember_cli + "\" run \"" +
                                source + "\" --fn main --passes " + passes_spec +
                                " 2>&1 1>NUL\"";
#else
    const std::string command = std::string("\"") + ember_cli + "\" run \"" +
                                source + "\" --fn main --passes " + passes_spec +
                                " 2>&1 1>/dev/null";
#endif
    std::fflush(nullptr);
    FILE* pipe = EMBER_POPEN(command.c_str(), "r");
    if (!pipe) {
        std::fprintf(stderr, "FAIL: %s --passes %s: could not start the child\n",
                     source, passes_spec);
        return 1;
    }
    std::string child_err;
    {
        char buf[4096];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, pipe)) > 0) child_err.append(buf, n);
    }
    const int rc = EMBER_PCLOSE(pipe);
    // Echo the child's stderr so a CTest log shows why it failed.
    if (!child_err.empty()) std::fputs(child_err.c_str(), stderr);

    // _pclose returns the child exit code directly on Windows, but on POSIX
    // pclose returns a wait() status that must be decoded with WEXITSTATUS.
#if defined(_WIN32)
    const int actual_exit = rc;
#else
    const int actual_exit = (rc != -1 && WIFEXITED(rc)) ? WEXITSTATUS(rc) : -1;
#endif

    if (actual_exit != expected_exit) {
        std::fprintf(stderr,
                     "FAIL: %s --passes %s: expected exit %d, got %d\n",
                     source, passes_spec, expected_exit, actual_exit);
        return 1;
    }
    if (expected_exit == 70) {
        // Only the host's trap report lines count (never script output).
        std::string trap_lines;
        size_t pos = 0;
        while (pos < child_err.size()) {
            size_t eol = child_err.find('\n', pos);
            if (eol == std::string::npos) eol = child_err.size();
            const std::string l = child_err.substr(pos, eol - pos);
            if (l.find("RUNTIME TRAP:") != std::string::npos) trap_lines += l + "\n";
            pos = eol + 1;
        }
        if (trap_lines.empty()) {
            std::fprintf(stderr,
                         "FAIL: %s --passes %s: exit 70 but no RUNTIME TRAP was reported\n",
                         source, passes_spec);
            return 1;
        }
        for (const std::string& r : reasons) {
            if (trap_lines.find(r) == std::string::npos) {
                std::fprintf(stderr,
                             "FAIL: %s --passes %s: the trap reported is not '%s'\n",
                             source, passes_spec, r.c_str());
                return 1;
            }
        }
    }
    std::printf("PASS: %s --passes %s -> exit %d (expected %d)%s\n",
                source, passes_spec, actual_exit, expected_exit,
                expected_exit == 70 && !reasons.empty() ? " with the expected trap" : "");
    return 0;
}

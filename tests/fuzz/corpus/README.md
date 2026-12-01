# tests/fuzz/corpus

Extra fuzz seeds and the place for crash reproducers. **Not** a test suite.

- The `*.ember` files are a 2026-07 snapshot of `tests/lang/`. Several are
  older versions of fixtures that have since changed or been renamed (for
  example `valid_switch_fallthrough_sema_error.ember`, now
  `tests/lang/sema_invalid_switch_fallthrough_into_case.ember`). Their
  names, `// expect:` lines and classifications mean nothing here: they are
  only inputs. `tests/lang/` is the maintained corpus.
- Every file in this directory (this README included) is replayed through every
  fuzz harness by the `fuzz_batch` ctest (`fuzz_batch_driver tests/lang
  tests/fuzz/corpus <build>/fuzz_em_seeds`), and the CI `fuzzer` job adds them
  to the lexer and compile fuzzers' seed corpora.
- To pin a crash found by libFuzzer, minimize it (`-minimize_crash=1`) and add
  the reproducer here as `crash_<harness>_<short-name>` (any extension). From
  then on `fuzz_batch` replays it on every platform, Windows included.
- `.em` seeds are not committed: a module carries a toolchain-specific build id
  and ABI hash, so a foreign-built `.em` is rejected at the header. The
  `fuzz_em_seeds` ctest and the CI job generate them with the build under test.

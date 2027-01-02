#!/usr/bin/env bash
# The count test's own script (console/linux/test_gl_counts.sh), tried without a graphics chip: a stand-in for the binary prints what the real one prints, with a
# long log behind the lines the script looks for, and a stand-in list holds two games. The script must pass when the numbers are the list's, fail and name the game
# when one game needs one more upload (and only that game), say "better" when it needs fewer, fail for a game that is not in the list or is in it and not run, and
# skip (exit 77, or fail with EMBER_REQUIRE_GL=1) without a software EGL device. The long log is the point of the first case: the script once looked for a line
# with `echo "$o" | grep -q`, and under `pipefail` a line that was there counted as missing whenever grep left before the echo had written everything.
# The folder it makes is small and is left where it is. Usage: test_gl_counts_script.sh <test_gl_counts.sh>
set -uo pipefail
SCRIPT="${1:-}"
[ -f "$SCRIPT" ] || { echo "usage: $0 <test_gl_counts.sh>" >&2; exit 2; }
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk T ember_gl_counts_script
mkdir -p "$T/repo/console/carts" "$T/repo/console/tests/shaders"
for c in one two; do printf '@shader\nfn s(x: f32, y: f32) -> i64 { return 1; }\n\n@on_tick\nfn tick() { shade(s); }\n' > "$T/repo/console/tests/shaders/$c.ember"; done
LIST="$T/repo/console/tests/gl_counts.txt"
write_list() { printf '# name passes switches uploads bytes\none 12 9 2 46080\ntwo 12 9 2 46080\n# max name passes switches uploads bytes\nmax one 12 9 2 46080\nmax two 12 9 2 46080\n' > "$LIST"; }
write_list
# the binary: the lines of a real run, then 400 KB of log (more than a pipe holds), then the count line
cat > "$T/bin" <<'E'
#!/usr/bin/env bash
cart=""
while [ $# -gt 0 ]; do if [ "$1" = --cart ]; then cart="$2"; fi; shift; done
echo "DISPLAY gles2 renderer=stand-in version=OpenGL_ES_3.2_stand-in"
echo "SHADER 0 compiled on the GPU in 0.1 ms (100 bytes of GLSL)"
echo "SHADER gpu on (stand-in)"
i=0
while [ "$i" -lt 4000 ]; do echo "console: line $i of a game that logs a great deal while it runs, as long as such a line may well be in a real run"; i=$((i + 1)); done
u=2; mu=2
if [ "$cart" = two ]; then u="${STANDIN_UPLOADS_TWO:-2}"; mu="${STANDIN_MAX_UPLOADS_TWO:-$u}"; fi
echo "GLCOUNT pictures=30 shader_pictures=30 fused=30 passes=12 switches=9 uploads=$u bytes=46080"
echo "GLCOUNT_MAX passes=12 switches=9 uploads=$mu bytes=46080"
E
cat > "$T/gltest" <<'E'
#!/usr/bin/env bash
if [ "${STANDIN_NO_DEVICE:-0}" = 1 ]; then echo "hardware=0"; else echo "software=0"; fi
E
chmod +x "$T/bin" "$T/gltest"
fails=0
run() { OUT="$(bash "$SCRIPT" "$T/bin" "$T/gltest" "$T/repo" "$@" 2>&1)"; RC=$?; }
check() { if ! eval "$2"; then fails=$((fails + 1)); echo "FAIL: $1 (exit $RC): $(printf '%s' "$OUT" | tail -n 4)" >&2; else echo "  [ok] $1"; fi; }
in_out() { grep -q -- "$1" <<<"$OUT"; }

unset EMBER_REQUIRE_GL
run; check "the list's own numbers pass, with a long log behind the lines the script reads" '[ "$RC" = 0 ] && in_out "gl counts: ok (2 games)"'
run --jobs 2; check "--jobs 2 passes with separate save dirs and deterministic output" '[ "$RC" = 0 ] && in_out "gl counts: ok (2 games)"'
STANDIN_UPLOADS_TWO=3 run; check "one more upload of one game fails and names it with both numbers" '[ "$RC" = 1 ] && in_out "^FAIL two: .*uploads 2 -> 3" && ! in_out "^FAIL one"'
STANDIN_MAX_UPLOADS_TWO=3 run; check "one more max upload (median unchanged) fails and names it" '[ "$RC" = 1 ] && in_out "^FAIL two: largest picture .*uploads 2 -> 3" && ! in_out "^FAIL one"'
STANDIN_UPLOADS_TWO=1 run; check "one upload fewer passes and is said" '[ "$RC" = 0 ] && in_out "\[better\] two: .*uploads 2 -> 1"'
STANDIN_MAX_UPLOADS_TWO=1 run; check "one max upload fewer passes and is said" '[ "$RC" = 0 ] && in_out "\[better\] two (max): .*uploads 2 -> 1"'
printf '# name passes switches uploads bytes\none 12 9 2 46080\nmax one 12 9 2 46080\n' > "$LIST"
run; check "a game that is not in the list fails" '[ "$RC" = 1 ] && in_out "^FAIL two: not in the list"'
printf '# name passes switches uploads bytes\none 12 9 2 46080\ntwo 12 9 2 46080\nmax one 12 9 2 46080\n' > "$LIST"
run; check "a game whose max line is missing from the list fails" '[ "$RC" = 1 ] && in_out "^FAIL two: max not in the list"'
printf '# name passes switches uploads bytes\none 12 9 2 46080\ntwo 12 9 2 46080\ngone 12 9 2 46080\nmax one 12 9 2 46080\nmax two 12 9 2 46080\n' > "$LIST"
run; check "a game in the list that is not run fails" '[ "$RC" = 1 ] && in_out "^FAIL gone: in the list but not run"'
write_list
STANDIN_NO_DEVICE=1 run; check "no software EGL device: SKIP (exit 77)" '[ "$RC" = 77 ] && in_out "^SKIP"'
STANDIN_NO_DEVICE=1 EMBER_REQUIRE_GL=1 run; check "no software EGL device with EMBER_REQUIRE_GL=1: a failure" '[ "$RC" = 1 ]'
[ "$fails" = 0 ] || { echo "gl counts script: $fails failed" >&2; exit 1; }
echo "gl counts script: ok"

#!/usr/bin/env bash
# The @shader example carts through the real binary under SDL's offscreen driver on a software EGL device (Mesa llvmpipe):
# the window drawn with the shaders on the GPU (an OpenGL ES 3.0 context) must be byte for byte the window of the same cart drawn by
# the core on the CPU (EMBER_GL_ES2=1 keeps the context out of the shader path). Exit 77 (ctest SKIP) without a software EGL device;
# EMBER_REQUIRE_GL=1 turns the SKIP into a failure. Usage: test_shader_native.sh <ember_pocket_native> <pocket_display_gl_test> <repo>
set -euo pipefail
BIN="${1:-}"; GLTEST="${2:-}"; REPO="${3:-}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ] || [ -z "$GLTEST" ] || [ ! -x "$GLTEST" ] || [ ! -d "$REPO/console/tests/shaders" ]; then
    echo "usage: $0 <ember_pocket_native> <pocket_display_gl_test> <repo>" >&2; exit 2
fi
skip() { if [ "${EMBER_REQUIRE_GL:-0}" = 1 ]; then echo "FAIL (EMBER_REQUIRE_GL=1): would skip: $*" >&2; exit 1; fi; echo "SKIP: $*"; exit 77; }
fail() { echo "FAIL: $*" >&2; exit 1; }
devs="$("$GLTEST" --list-egl-devices 2>&1 || true)"
idx="$(echo "$devs" | sed -n 's/^software=\([0-9][0-9]*\)$/\1/p' | head -n 1)"
[ -n "$idx" ] || skip "no software EGL device"
export SDL_HINT_EGL_DEVICE="$idx" LIBGL_ALWAYS_SOFTWARE=1 EMBER_SHADER_PACE=off EMBER_DISPLAY_LADDER=off SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk T ember_shader_e2e
mkdir "$T/scripts" "$T/saves"
FILES=()
# (the pictures are not in FILES: run is called in a subshell, what it adds there is lost; 36 MB stayed behind after every run)
for c in "$REPO"/console/tests/shaders/*.ember; do cp "$c" "$T/scripts/"; FILES+=("$T/scripts/$(basename "$c")"); done
run() {  # run <cart> <out.ppm> [env...]
    # (the time is there for a run that hangs: `turns` on the processor took more than 120 s on a machine with four times as much to do as it has cores)
    local cart="$1" out="$2"; shift 2
    env "$@" timeout -k 5 400 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart "$cart" --seed 42 --ticks "${NT:-30}" --no-audio \
        --width 640 --height 480 --border handheld --status off --display soft --jit-retry --dump-window-ppm "$out" ${MORE:-} 2>&1
}
n=0
for f in "$REPO"/console/tests/shaders/*.ember; do
    c="$(basename "$f" .ember)"
    g="$(run "$c" "$T/$c.gpu.ppm" X=1 EMBER_DUMP_WINDOW_GPU=1)" || fail "$c: the GPU run failed: $g"
    grep -q 'OpenGL ES 2.0 unavailable' <<< "$g" && skip "no offscreen OpenGL ES context"
    grep -q '^SHADER gpu on' <<< "$g" || { grep -q 'shader: the GPU path is off' <<< "$g" && fail "$c: $g"; skip "the context has no ES 3.0 ($(grep -m 1 '^DISPLAY' <<< "$g" || true))"; }
    p="$(run "$c" "$T/$c.cpu.ppm" EMBER_GL_ES2=1)" || fail "$c: the CPU run failed: $p"
    grep -q '^SHADER gpu on' <<< "$p" && fail "$c: EMBER_GL_ES2=1 still used the GPU path"
    if ! cmp -s "$T/$c.gpu.ppm" "$T/$c.cpu.ppm"; then
        case "$c" in
            vox*)   # the block world: the chip fuses multiply-adds and the CPU twin does not, so a few pixels differ by a little (a few of 255 at worst): at most 4 of 255, in at most 1% of the pixels
                d="$({ cmp -l "$T/$c.gpu.ppm" "$T/$c.cpu.ppm" || true; } | awk 'function o(s,  i, v) { v = 0; for (i = 1; i <= length(s); i++) v = v * 8 + substr(s, i, 1); return v }
                    { d = o($2) - o($3); if (d < 0) d = -d; if (d > m) m = d; px[int(($1 - 1) / 3)] = 1 } END { n = 0; for (k in px) n++; print m + 0, n }')"
                set -- $d
                total="$(( $(head -c 20 "$T/$c.cpu.ppm" | sed -n '2s/^\([0-9]*\) \([0-9]*\).*/\1 * \2/p') ))"
                [ "$1" -le 4 ] && [ $(( $2 * 100 )) -le "$total" ] || fail "$c: the block world on the GPU differs from the CPU one by more than 4 of 255 or in more than 1% of the pixels (largest $1, $2 of $total pixels)"
                echo "  (tolerance) $c: $2 of $total pixels differ, at most $1 of 255" ;;
            *) fail "$c: the window drawn on the GPU differs from the CPU one" ;;
        esac
    fi
    echo "  [ok] $c: GPU window == CPU window ($(echo "$g" | sed -n 's/^SHADER [0-9]* compiled on the GPU in \([0-9.]*\) ms.*/compile \1 ms/p' | head -1))"
    n=$((n + 1))
done
# The programs a cart has the chip build in one run are counted (plan_GPU_SHADERS 10.1): 32 shaders, eight others in every picture, stay on the chip (each is built once); with the limit set to
# 20 the third picture goes over it, and the processor draws the cart for the rest of the run, the same picture.
cp "$REPO/console/tests/shaders_hostile/shaders_in_turn.ember" "$T/scripts/"; FILES+=("$T/scripts/shaders_in_turn.ember")
p="$(run shaders_in_turn "$T/turn.cpu.ppm" EMBER_GL_ES2=1)" || fail "32 shaders: the CPU run failed: $p"
g="$(run shaders_in_turn "$T/turn.gpu.ppm" X=1 EMBER_DUMP_WINDOW_GPU=1)" || fail "32 shaders: the GPU run failed: $g"
b="$(grep -cE '^SHADER [0-9]+ (compiled on the GPU|loaded from its saved program)' <<< "$g" || true)"
[ "$b" = 32 ] && ! grep -q 'the GPU path is off' <<< "$g" || fail "32 shaders: $b programs were built, 32 expected, or the chip was given up: $g"
cmp -s "$T/turn.gpu.ppm" "$T/turn.cpu.ppm" || fail "32 shaders: the window drawn on the GPU differs from the CPU one"
g="$(run shaders_in_turn "$T/turn.lim.ppm" EMBER_SHADER_BUILDS=20 EMBER_DUMP_WINDOW_GPU=1)" || fail "32 shaders, limit 20: the run failed: $g"
b="$(grep -cE '^SHADER [0-9]+ (compiled on the GPU|loaded from its saved program)' <<< "$g" || true)"
[ "$b" = 20 ] && grep -q 'the GPU path is off (the chip was to build more than 20 programs in one run)' <<< "$g" || fail "32 shaders, limit 20: $b programs were built, 20 expected, and then the processor: $g"
cmp -s "$T/turn.lim.ppm" "$T/turn.cpu.ppm" || fail "32 shaders, limit 20: the window differs from the processor's"
echo "  [ok] 32 shaders in turn: 32 builds on the chip; with a limit of 20 the processor draws from the 21st on"
# The pause screen in the middle of a run (a tap of Select + Start at tick 20, again at 45): the grids a shader fills live on the chip, and they must still
# be there when the game goes on. grid_heat holds heat from its first tick.
NT=110 MORE="--messages on --input 20:192,25:0,45:192,50:0"
g="$(run grid_heat "$T/pause.gpu.ppm" X=1 EMBER_DUMP_WINDOW_GPU=1)" || fail "pause: the GPU run failed: $g"
grep -q '^SHADER gpu on' <<< "$g" || fail "pause: the GPU path was not used: $g"
p="$(run grid_heat "$T/pause.cpu.ppm" EMBER_GL_ES2=1)" || fail "pause: the CPU run failed: $p"
MORE=""
q="$(run grid_heat "$T/nopause.cpu.ppm" EMBER_GL_ES2=1)" || fail "pause: the CPU run without a pause failed: $q"
unset NT
cmp -s "$T/pause.cpu.ppm" "$T/nopause.cpu.ppm" && fail "pause: the run with the pause shows the picture of the run without one (the game did not pause)"
cmp -s "$T/pause.gpu.ppm" "$T/pause.cpu.ppm" || fail "pause: after the pause screen the window drawn on the GPU differs from the CPU one (the grids on the chip were lost)"
echo "  [ok] pause: the grids on the chip are kept over the pause screen (GPU window == CPU window after it)"
# A lost graphics context (EMBER_TEST_LOSE_CONTEXT=N: the program drops its context at tick N and makes a new one; the CPU run forgets what only the chip held,
# as the core does at that moment): the chip's window after the new context must equal the CPU's, for carts whose pictures depend on what the chip kept
# (the picture before, grids a shader fills). Control: a chip that lost its context while the CPU run did not must differ, so the test cannot be blind.
# (return_neg, leave_moving, leave_flat: the picture beneath a call is sent to the chip only when it changed, so the new context must be sent it again)
for c in grid_water last_halves last_drift return_neg leave_moving leave_flat; do
    [ -f "$T/scripts/$c.ember" ] || continue
    NT=30; L=12; [ "$c" = grid_water ] && { NT=70; L=50; }   # (the water's first drop falls at tick 40)
    export NT
    g="$(run "$c" "$T/$c.lost.gpu.ppm" X=1 EMBER_DUMP_WINDOW_GPU=1 EMBER_TEST_LOSE_CONTEXT=$L)" || fail "$c: the run that loses its context failed: $g"
    grep -q '^DISPLAY context back' <<< "$g" || fail "$c: no new context after the loss: $g"
    p="$(run "$c" "$T/$c.lost.cpu.ppm" EMBER_GL_ES2=1 EMBER_TEST_LOSE_CONTEXT=$L)" || fail "$c: the CPU run with a forget failed: $p"
    cmp -s "$T/$c.lost.gpu.ppm" "$T/$c.lost.cpu.ppm" || fail "$c: after a lost context the chip's window differs from the CPU's"
    if [ "$c" = grid_water ] || [ "$c" = last_drift ]; then
        k="$(run "$c" "$T/$c.nolost.ppm" X=1 EMBER_DUMP_WINDOW_GPU=1)" || fail "$c: the run without a loss failed: $k"
        cmp -s "$T/$c.lost.gpu.ppm" "$T/$c.nolost.ppm" && fail "$c: control: a lost context changed nothing, so the test sees nothing"
    fi
    echo "  [ok] $c: a lost context at tick $L of $NT, then the chip == the CPU"
done
# The context lost twice while one cart runs: the second time the cart's shaders go to the processor for the rest of its run (a cart whose shader makes the
# driver drop the context must not make the program get one new context after another). The window still equals the CPU's.
NT=40
g="$(run last_drift "$T/twice.gpu.ppm" X=1 EMBER_DUMP_WINDOW_GPU=1 EMBER_TEST_LOSE_CONTEXT=12,20)" || fail "lost twice: the run failed: $g"
[ "$(echo "$g" | grep -c '^DISPLAY context back')" = 2 ] || fail "lost twice: want two new contexts: $g"
grep -q '^DISPLAY context lost 2 times (2 in this run): the CPU draws the shaders' <<< "$g" || fail "lost twice: the cart's shaders stayed on the chip: $g"
grep -q 'shaders on the processor\|shaders on the chip' <<< "$g" || fail "lost twice: no line about the new context: $g"
p="$(run last_drift "$T/twice.cpu.ppm" EMBER_GL_ES2=1 EMBER_TEST_LOSE_CONTEXT=12,20)" || fail "lost twice: the CPU run failed: $p"
cmp -s "$T/twice.gpu.ppm" "$T/twice.cpu.ppm" || fail "lost twice: the window differs from the CPU's"
echo "  [ok] a context lost twice in one cart: its shaders are drawn by the processor from then on, the window == the CPU's"
unset NT
# From one cart with a grid into another through the launcher (A starts the first cart, Select + Start and MENU go back, Right and A start the second): both
# carts have two shaders, and the second cart's grid must be filled by its own shader from its first tick on.
mkdir -p "$T/switch/scripts"
cat > "$T/switch/scripts/aa.ember" <<'CART'
@grid(40, 36) @shader fn g(x: i64, y: i64) -> i64 { return g[x, y] + 1; }
@shader fn v(x: f32, y: f32) -> i64 { return g[(x as i64) / 4, (y as i64) / 4] & 15; }
@on_tick fn tick() { fill(g); shade(v); }
CART
sed 's/+ 1; }/+ 3; }/' "$T/switch/scripts/aa.ember" > "$T/switch/scripts/bb.ember"
FILES+=("$T/switch/scripts/aa.ember" "$T/switch/scripts/bb.ember")
sw() {  # sw <out.ppm> [env...]
    local out="$1" s; shift; s="$(mktemp -d "$T/switch/saves.XXXX")"   # each run its own saves: the start menu begins on the game it started last
    env "$@" timeout -k 5 400 "$BIN" --scripts-dir "$T/switch/scripts" --saves-dir "$s" --seed 42 --ticks 150 --no-audio --width 640 --height 480 \
        --border handheld --status off --display soft --jit-retry --messages on --input "10:16,12:0,40:192,45:0,60:8,62:0,65:8,67:0,70:16,72:0,90:2,92:0,100:16,102:0" \
        --dump-window-ppm "$out" 2>&1
}
g="$(sw "$T/switch.gpu.ppm" X=1 EMBER_DUMP_WINDOW_GPU=1)" || fail "cart switch: the GPU run failed: $g"
grep -q '^SHADER gpu on' <<< "$g" || fail "cart switch: the GPU path was not used: $g"
grep -q '^DONE cart=bb ticks=150 launches=2' <<< "$g" || fail "cart switch: the run did not end in the second cart: $(grep -E 'LAUNCH|DONE' <<< "$g")"
p="$(sw "$T/switch.cpu.ppm" EMBER_GL_ES2=1)" || fail "cart switch: the CPU run failed: $p"
grep -q '^DONE cart=bb ticks=150 launches=2' <<< "$p" || fail "cart switch: the CPU run did not end in the second cart: $(grep -E 'LAUNCH|DONE' <<< "$p")"
cmp -s "$T/switch.gpu.ppm" "$T/switch.cpu.ppm" || fail "cart switch: the second cart's window on the GPU differs from the CPU's (its grid was filled by another shader)"
echo "  [ok] cart switch: the second cart's grid is filled by its own shader (GPU window == CPU window)"
echo "test_shader_native: PASS ($n carts)"

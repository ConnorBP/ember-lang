#!/usr/bin/env bash
# The web host's WebGL2 shader path (web/console/shader.js) in headless Chromium on SwiftShader: console/tests/web_shader_page.html loads the real
# wasm module, draws the example shaders on WebGL2 and compares the pictures with the core's CPU ones. Exit 77 (ctest SKIP) without chromium.
# Usage: test_web_shader.sh <repo>   (WEB_SHADER_PAGES: other pages, ctest web_shader_endless; WEB_SHADER_PAGE_SECONDS: real seconds for one page)
set -euo pipefail
REPO="${1:-}"
[ -d "$REPO/web/console" ] || { echo "usage: $0 <repo>" >&2; exit 2; }
CHROME="$(command -v chromium || command -v chromium-browser || command -v google-chrome || true)"
if [ -z "$CHROME" ] || ! command -v python3 >/dev/null; then echo "SKIP: no chromium"; [ "${EMBER_REQUIRE_GL:-0}" = 1 ] && exit 1; exit 77; fi
T="$(mktemp -d "${TMPDIR:-/tmp}/ember_web_shader.XXXXXX")"
PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
# the served root holds the repo's web/ and console/ and, when node is there, Cairnlight's bench carts as /gen/ (web_shader_cairn_page)
mkdir "$T/root"; ln -s "$REPO/console" "$T/root/console"
if [ -n "${EMBER_WEB_MODULE_DIR:-}" ]; then   # a module built elsewhere (the repo's own is rebuilt when a branch lands): web/ with only the module files from that folder
    mkdir "$T/root/web" "$T/root/web/console"
    for f in "$REPO"/web/console/*; do ln -s "$f" "$T/root/web/console/$(basename "$f")"; done
    for f in ember_console.js ember_console.wasm; do [ -e "$EMBER_WEB_MODULE_DIR/$f" ] && { rm -f "$T/root/web/console/$f"; ln -s "$EMBER_WEB_MODULE_DIR/$f" "$T/root/web/console/$f"; }; done
else
    ln -s "$REPO/web" "$T/root/web"
fi
CAIRN="${CAIRN_REPO:-$REPO}"   # the tree whose Cairnlight carts are drawn (the joiner: the same)
if command -v node >/dev/null && [ -f "$CAIRN/tools/make_cairnlight_bench_carts.cjs" ]; then
    mkdir "$T/root/gen"; node "$CAIRN/tools/make_cairnlight_bench_carts.cjs" "$CAIRN" "$T/root/gen" >/dev/null 2>&1 || true
fi
python3 -m http.server "$PORT" --bind 127.0.0.1 -d "$T/root" >"$T/http.log" 2>&1 &
SRV=$!
# Never delete through $T/root/web when it is a link: it leads into the repository (this once removed every file of web/console).
cleanup() {
    kill "$SRV" 2>/dev/null || true
    if [ -L "$T/root/web" ]; then rm -f "$T/root/web"
    else for f in "$T"/root/web/console/*; do if [ -L "$f" ]; then rm -f "$f"; fi; done; fi
    rm -f "$T/http.log" "$T/out.html" "$T/root/console" "$T"/root/gen/*; rmdir "$T/root/web/console" "$T/root/web" "$T/root/gen" "$T/root" 2>/dev/null || true; rmdir "$T/profile" "$T" 2>/dev/null || true
    if [ "$(ls "$REPO/web/console" | wc -l)" -ne "$REPO_FILES" ]; then echo "FAIL: the cleanup changed the files of $REPO/web/console" >&2; exit 1; fi
}
REPO_FILES=$(ls "$REPO/web/console" | wc -l)
trap cleanup EXIT
sleep 1
mkdir "$T/profile"
for PAGE in ${WEB_SHADER_PAGES:-web_shader_page web_shader_loss_page web_shader_vox_page web_shader_fuse_page web_shader_cairn_page web_shader_pace_page web_shader_see_page}; do   # the second loses and restores the WebGL context (a phone switching tabs)
    # The page's time is virtual: it runs while the page waits. Ten minutes of it cost nothing on a quick machine and give a slow software GPU
    # (it builds Cairnlight's big program) the 150 real seconds of `timeout`.
    # Chromium sometimes gives the page back before its script has ended (its virtual time runs out while a busy machine still loads the module):
    # the log says "running" then, or nothing. That page is asked again, three times at most; a page that says FAIL is never asked again.
    for TRY in 1 2 3; do
        timeout -k 5 "${WEB_SHADER_PAGE_SECONDS:-150}" "$CHROME" --headless=new --no-sandbox --disable-gpu-sandbox --use-angle=swiftshader --enable-unsafe-swiftshader --user-data-dir="$T/profile" \
            --virtual-time-budget=600000 --dump-dom "http://127.0.0.1:$PORT/console/tests/$PAGE.html" >"$T/out.html" 2>"$T/err.log" || true
        rm -f "$T/err.log"
        if sed -n '/<pre id="log">/,/<\/pre>/p' "$T/out.html" | sed 's/<[^>]*>//g' | grep -q -E '^(PASS|FAIL|FAILED|NO WEBGL2|SKIP)'; then break; fi
        echo "INFO $PAGE was not finished (try $TRY)"
    done
    sed -n '/<pre id="log">/,/<\/pre>/p' "$T/out.html" | sed 's/<[^>]*>//g; s/^web_shader_page//' > "$T/log.txt"
    cat "$T/log.txt"
    rm -f "$T/log.txt"
    if sed -n '/<pre id="log">/,/<\/pre>/p' "$T/out.html" | grep -q '^NO WEBGL2'; then echo "SKIP: this Chromium has no WebGL2"; [ "${EMBER_REQUIRE_GL:-0}" = 1 ] && exit 1; exit 77; fi
    grep -q "^PASS $PAGE" <(sed -n '/<pre id="log">/,/<\/pre>/p' "$T/out.html" | sed 's/<[^>]*>//g') || { echo "FAIL: $PAGE did not pass"; exit 1; }
done
echo "test_web_shader: PASS"

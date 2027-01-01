#!/usr/bin/env bash
# The web host's WebGL2 shader path (web/console/shader.js) in headless Chromium on SwiftShader: console/tests/web_shader_page.html loads the real
# wasm module, draws the example shaders on WebGL2 and compares the pictures with the core's CPU ones. Exit 77 (ctest SKIP) without chromium.
# Usage: test_web_shader.sh <repo>   (WEB_SHADER_PAGES: other pages, ctest web_shader_endless and web_shader_memory; WEB_SHADER_PAGE_SECONDS: real seconds for one page)
set -euo pipefail
REPO="${1:-}"
[ -d "$REPO/web/console" ] || { echo "usage: $0 <repo>" >&2; exit 2; }
CHROME="$(command -v chromium || command -v chromium-browser || command -v google-chrome || true)"
if [ -z "$CHROME" ] || ! command -v python3 >/dev/null; then echo "SKIP: no chromium"; [ "${EMBER_REQUIRE_GL:-0}" = 1 ] && exit 1; exit 77; fi
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk T ember_web_shader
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
# The server hands out the files and takes the page's own report. It adds a few lines to every test page: once its log says PASS, FAILED or
# NO WEBGL2, the page sends it to /__done. Chromium runs in real time: with --virtual-time-budget its clock jumped ahead while the wasm module was
# still being compiled in the background, and a slow machine gave pages back half done.
cat > "$T/serve.py" <<'PY'
import http.server, os, sys
root, out = sys.argv[2], sys.argv[3]
TAIL = b"""<script>(function(){var t=setInterval(function(){var e=document.getElementById('log'),x=e?e.textContent:'';
if(/^(PASS web_shader|FAILED|NO WEBGL2)/m.test(x)){clearInterval(t);fetch('/__done',{method:'POST',body:x});}},200);})();</script>"""
class H(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *a, **k): super().__init__(*a, directory=root, **k)
    def log_message(self, *a): sys.stderr.write('%s %s\n' % (self.command, self.path)); sys.stderr.flush()   # into http.log: shown when a page does not finish
    def do_GET(self):
        path = self.translate_path(self.path)
        if not path.endswith('.html') or not os.path.isfile(path): return super().do_GET()
        body = open(path, 'rb').read() + TAIL
        self.send_response(200); self.send_header('Content-Type', 'text/html; charset=utf-8'); self.send_header('Content-Length', str(len(body)))
        self.end_headers(); self.wfile.write(body)
    def do_POST(self):
        d = self.rfile.read(int(self.headers.get('Content-Length', '0')))
        self.send_response(204); self.end_headers()
        if self.path == '/__done':
            with open(out + '.part', 'wb') as f: f.write(d)
            os.replace(out + '.part', out)
http.server.ThreadingHTTPServer(('127.0.0.1', int(sys.argv[1])), H).serve_forever()
PY
python3 -I "$T/serve.py" "$PORT" "$T/root" "$T/log.txt" >"$T/http.log" 2>&1 &
SRV=$!
# Never delete through $T/root/web when it is a link: it leads into the repository (this once removed every file of web/console).
cleanup() {
    [ -n "${CH:-}" ] && kill "$CH" 2>/dev/null
    kill "$SRV" 2>/dev/null || true
    if [ -L "$T/root/web" ]; then rm -f "$T/root/web"
    else for f in "$T"/root/web/console/*; do if [ -L "$f" ]; then rm -f "$f"; fi; done; fi
    rm -f "$T/http.log" "$T/err.log" "$T/log.txt" "$T/serve.py" "$T/root/console" "$T"/root/gen/*; rmdir "$T/root/web/console" "$T/root/web" "$T/root/gen" "$T/root" 2>/dev/null || true; rmdir "$T/profile" "$T" 2>/dev/null || true
    if [ "$(ls "$REPO/web/console" | wc -l)" -ne "$REPO_FILES" ]; then echo "FAIL: the cleanup changed the files of $REPO/web/console" >&2; exit 1; fi
}
REPO_FILES=$(ls "$REPO/web/console" | wc -l)
tidy_trap cleanup
sleep 1
mkdir "$T/profile"
for PAGE in ${WEB_SHADER_PAGES:-web_shader_page web_shader_loss_page web_shader_vox_page web_shader_fuse_page web_shader_cairn_page web_shader_pace_page web_shader_see_page web_shader_shapes_page web_shader_glass_page}; do   # the second loses and restores the WebGL context (a phone switching tabs)
    rm -f "$T/log.txt"
    LEFT=$(( ${WEB_SHADER_PAGE_SECONDS:-240} * 5 )); START=0
    while :; do
        START=$((START + 1)); [ "$START" = 1 ] || mkdir "$T/profile$START"
        "$CHROME" --headless=new --no-sandbox --disable-gpu-sandbox --use-angle=swiftshader --enable-unsafe-swiftshader --user-data-dir="$T/profile${START#1}" \
            --remote-debugging-port=0 --disable-background-timer-throttling "http://127.0.0.1:$PORT/console/tests/$PAGE.html" >"$T/err.log" 2>&1 &
        CH=$!
        # a browser that hangs in its own start asks for nothing, ever (seen on a CI machine: 480 seconds, no file). The page itself is the first
        # thing it asks for, long before any work: when that has not come after a minute, this browser is ended and a new one begins (three in all).
        SILENT=$(( ${WEB_SHADER_START_SECONDS:-60} * 5 ))
        while [ ! -f "$T/log.txt" ] && [ "$LEFT" -gt 0 ] && kill -0 "$CH" 2>/dev/null; do
            sleep 0.2; LEFT=$((LEFT - 1))
            if [ "$SILENT" -gt 0 ]; then
                if grep -q "GET .*/$PAGE.html" "$T/http.log"; then SILENT=-1; else SILENT=$((SILENT - 1)); fi
            fi
            [ "$SILENT" = 0 ] && [ "$START" -lt 3 ] && break
        done
        { [ "$SILENT" = 0 ] && [ "$START" -lt 3 ] && [ ! -f "$T/log.txt" ]; } || break
        echo "  $PAGE: browser $START asked for nothing in ${WEB_SHADER_START_SECONDS:-60} seconds; starting another one"
        kill "$CH" 2>/dev/null || true; wait "$CH" 2>/dev/null || true; CH=""
        LEFT=$(( ${WEB_SHADER_PAGE_SECONDS:-240} * 5 ))
    done
    kill "$CH" 2>/dev/null || true; wait "$CH" 2>/dev/null || true; CH=""
    if [ ! -f "$T/log.txt" ]; then
        if [ "$LEFT" -gt 0 ]; then echo "FAIL: $PAGE: Chromium ended by itself"; tail -5 "$T/err.log"; else
            # a page that hangs and a page that is only slow look alike from here: say which files it asked for (none: the browser never started) and what the browser wrote
            echo "FAIL: $PAGE was not finished after ${WEB_SHADER_PAGE_SECONDS:-240} seconds"
            echo "  asked for $(grep -c GET "$T/http.log" 2>/dev/null || true) files in this run, the last:"; grep GET "$T/http.log" 2>/dev/null | tail -3; echo "  the browser's own lines:"; tail -8 "$T/err.log"
        fi
        exit 1
    fi
    sed 's/^web_shader_page//' "$T/log.txt"; echo
    if grep -q '^NO WEBGL2' "$T/log.txt"; then echo "SKIP: this Chromium has no WebGL2"; [ "${EMBER_REQUIRE_GL:-0}" = 1 ] && exit 1; exit 77; fi
    grep -q "^PASS $PAGE" "$T/log.txt" || { echo "FAIL: $PAGE did not pass"; exit 1; }
done
echo "test_web_shader: PASS"

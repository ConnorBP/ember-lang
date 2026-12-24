#!/usr/bin/env bash
# Frame times of the web shader path in headless Chromium (SwiftShader: a CPU rasteriser, so the numbers compare builds, they are not a GPU's).
# Usage: web_shader_bench.sh <web_repo> <pages_repo> <cart_dir_or_-> [frames]
#   web_repo   the tree whose web/console/*.js and modules are measured (another worktree gives the "before")
#   pages_repo the tree that holds console/tests/web_shader_bench_page.html and console/tests/shaders
#   cart_dir   a folder of extra carts, e.g. made by tools/make_cairnlight_bench_carts.cjs (the Cairnlight ones are picked by name); - for none
# Real time, so no virtual-time budget: the page POSTs its lines back to this script's server.
set -euo pipefail
WEB="$(cd "$1" && pwd)"; PAGES="$(cd "$2" && pwd)"; CARTS="${3:--}"; FRAMES="${4:-12}"
CHROME="$(command -v chromium || command -v chromium-browser || command -v google-chrome || true)"
[ -n "$CHROME" ] || { echo "SKIP: no chromium"; exit 77; }
T="$(mktemp -d "${TMPDIR:-/tmp}/ember_web_bench.XXXXXX")"
mkdir "$T/root" "$T/profile"
ln -s "$WEB/web" "$T/root/web"; ln -s "$PAGES/console" "$T/root/console"
[ "$CARTS" = "-" ] || ln -s "$(cd "$CARTS" && pwd)" "$T/root/bench"
PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1",0)); print(s.getsockname()[1]); s.close()')
cat > "$T/srv.py" <<PY
import http.server, sys, os
class H(http.server.SimpleHTTPRequestHandler):
    def do_POST(self):
        n = int(self.headers.get('Content-Length', 0))
        open(os.path.join("$T", "result.txt"), "wb").write(self.rfile.read(n))
        self.send_response(200); self.end_headers()
    def log_message(self, *a): pass
http.server.ThreadingHTTPServer(("127.0.0.1", $PORT), lambda *a, **k: H(*a, directory="$T/root", **k)).serve_forever()
PY
python3 "$T/srv.py" & SRV=$!
CH=""
cleanup() { kill "$SRV" $CH 2>/dev/null || true; }
trap cleanup EXIT
sleep 1
LIST="../tests/shaders/plasma.ember,../tests/shaders/water.ember,../tests/shaders/warp.ember,../carts/hello.ember"
if [ "$CARTS" != "-" ]; then LIST="../../bench/cl_day_v40_full.ember,../../bench/cl_night_v40_full.ember,$LIST"; fi
URL="http://127.0.0.1:$PORT/console/tests/web_shader_bench_page.html?post=1&${EXTRA:-}&frames=$FRAMES&warm=${WARM:-900}&fuse=${FUSE:-1}&carts=$LIST"
"$CHROME" --headless=new --no-sandbox --disable-gpu-sandbox --use-angle=swiftshader --enable-unsafe-swiftshader --user-data-dir="$T/profile" "$URL" >/dev/null 2>&1 &
CH=$!
for i in $(seq 1 600); do [ -s "$T/result.txt" ] && break; sleep 1; done
[ -s "$T/result.txt" ] || { echo "FAIL: no result in 600 s"; exit 1; }
cat "$T/result.txt"; echo

#!/usr/bin/env bash
# console/linux/test_market_live.sh - Live end-to-end test for native Linux Ember Pocket Cart Market:
#   1. Starts local HTTP market server (Node tools/market/server.cjs, or Python fallback if node unavailable)
#   2. Drives ember_pocket_native --headless --market-url ... --market-pubkey ... through:
#      - SELECT tap-release -> Market tab -> fetch catalog + 24x24 icon render (PPM check)
#      - One-press START Install & Instant Launch -> save slot write (.sav verification)
#      - v2 cart update -> verifies .ember upgraded AND .sav slot preserved
#      - Tampered hash rejection -> verifies existing .ember untouched
#      - Official Ed25519 signed launcher bootloader self-update -> reloads updated bootloader
#      - Corrupted/trapping launcher.ember override -> watchdog quarantines & falls back to embedded launcher
#
# Usage:
#   bash console/linux/test_market_live.sh /path/to/ember_pocket_native
set -euo pipefail

if [ "$#" -lt 1 ]; then
    echo "usage: $0 <path-to-ember_pocket_native>" >&2
    exit 2
fi
BIN="$1"
if [ ! -x "$BIN" ]; then
    echo "error: binary not executable: $BIN" >&2
    exit 2
fi
run_bin() {
    if [ -n "${EMBER_RUNNER:-}" ]; then
        # shellcheck disable=SC2086
        $EMBER_RUNNER "$BIN" "$@"
    else
        "$BIN" "$@"
    fi
}

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
WORK="$(mktemp -d "${TMPDIR:-/tmp}/ember_market_live.XXXXXX")"
SRV_PID=""
cleanup() {
    if [ -n "$SRV_PID" ]; then
        kill "$SRV_PID" 2>/dev/null || true
        wait "$SRV_PID" 2>/dev/null || true
    fi
    rm -rf "$WORK"
}
trap cleanup EXIT

SCRIPTS_DIR="$WORK/scripts"
SAVES_DIR="$WORK/saves"
MARKET_DIR="$WORK/market_carts"
mkdir -p "$SCRIPTS_DIR" "$SAVES_DIR" "$MARKET_DIR"

# Locate node (check PATH, emsdk, nvm)
NODE_BIN=""
if command -v node >/dev/null 2>&1; then
    NODE_BIN="$(command -v node)"
elif [ -d "$HOME/emsdk/node" ]; then
    CAND="$(ls -d "$HOME"/emsdk/node/*/bin/node 2>/dev/null | tail -n 1 || true)"
    [ -x "$CAND" ] && NODE_BIN="$CAND"
fi

SEED_HEX="11223344556677889900aabbccddeeff00112233445566778899aabbccddeeff"

if [ -z "$NODE_BIN" ]; then
    echo "== [fallback] node not found; testing Python static HTTP /api/v1 market fetch + install + watchdog"
    python3 - "$MARKET_DIR" "$WORK/static_api" <<'PY'
import os, sys, json, struct, hashlib
api_dir = sys.argv[2]
os.makedirs(os.path.join(api_dir, "carts", "demo-cart"), exist_ok=True)
src = (
    "// @cart.version: 1.0.0\n// @cart.version_code: 100\n"
    "@entry\nfn boot() -> i64 { save(0, 4242); return 1; }\n"
    "@on_tick\nfn tick() { cls(4); color(14); cursor(8, 8); text(\"DEMO V1\"); }\n"
).encode("utf-8")
w, h = 24, 24
rb = ((w * 24 + 31) // 32) * 4
pix = bytes([64, 169, 255] * w + [0] * (rb - w * 3)) * h
bmp = struct.pack('<2sIHHI', b'BM', 54 + len(pix), 0, 0, 54) + struct.pack('<IiiHHIIiiII', 40, w, h, 1, 24, 0, len(pix), 0, 0, 0, 0) + pix
open(os.path.join(api_dir, "carts", "demo-cart", "cart.ember"), "wb").write(src)
open(os.path.join(api_dir, "carts", "demo-cart", "icon.bmp"), "wb").write(bmp)
idx = {
    "format": "ember-pocket-market", "api_version": 1, "generated_at": "2026-01-01T00:00:00Z",
    "latest_runtime": {"version": "1.2.0", "version_code": 10200, "url": "https://ember.segfault.site/"},
    "official_pubkeys": [],
    "carts": [{
        "kind": "game", "slug": "demo-cart", "title": "Demo Cart", "author": "PyTest", "tag": "ARCADE",
        "version": "1.0.0", "version_code": 100, "min_runtime_version": 10000,
        "size_bytes": len(src), "sha256": hashlib.sha256(src).hexdigest(),
        "has_icon": True, "icon_size_bytes": len(bmp), "icon_sha256": hashlib.sha256(bmp).hexdigest(),
        "official": False, "pubkey": "", "signature": "",
        "cart_url": "carts/demo-cart/cart.ember", "icon_url": "carts/demo-cart/icon.bmp"
    }]
}
open(os.path.join(api_dir, "index.json"), "w").write(json.dumps(idx))
PY
    python3 -c "
import http.server, socketserver, sys
class H(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *a, **kw): super().__init__(*a, directory=sys.argv[1], **kw)
    def log_message(self, *a): pass
s = socketserver.TCPServer(('127.0.0.1', 0), H)
print(s.server_address[1], flush=True)
s.serve_forever()
" "$WORK/static_api" > "$WORK/srv.port" &
    SRV_PID=$!
    for _ in $(seq 1 30); do [ -s "$WORK/srv.port" ] && break; sleep 0.1; done
    PORT="$(cat "$WORK/srv.port")"
    run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
        --market-url "http://127.0.0.1:$PORT" --ticks 20 --input "1:128,3:0,6:64,8:0" \
        --dump-ppm "$WORK/mkt.ppm" > "$WORK/run1.log"
    grep -q "MARKET INSTALL slug=demo-cart vc=100" "$WORK/run1.log"
    python3 - "$SCRIPTS_DIR/demo-cart.epsav" <<'PY'
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
assert len(data) == 276 and data[:4] == b"EPSV"
assert (zlib.crc32(data[:16] + data[20:]) & 0xFFFFFFFF) == struct.unpack("<I", data[16:20])[0]
assert struct.unpack("<64i", data[20:])[0] == 4242
PY
    echo "test_market_live (python fallback): PASS"
    exit 0
fi

# Generate test keypair and seed initial market cart + start live tools/market/server.cjs
PUBKEY_HEX="$("$NODE_BIN" -e "
const MC = require('$REPO_ROOT/tools/market/crypto.cjs');
console.log(MC.ed25519KeypairFromSeed('$SEED_HEX').pubkeyHex);
")"

"$NODE_BIN" "$REPO_ROOT/tools/market/server.cjs" \
    --host 127.0.0.1 --port 0 --carts-dir "$MARKET_DIR" --pubkey "$PUBKEY_HEX" \
    > "$WORK/srv.log" 2>&1 &
SRV_PID=$!

PORT=""
for _ in $(seq 1 50); do
    if grep -q '^READY http://127.0.0.1:' "$WORK/srv.log" 2>/dev/null; then
        PORT="$(sed -n 's|^READY http://127.0.0.1:\([0-9]*\)/api/v1.*|\1|p' "$WORK/srv.log" | head -n 1)"
        break
    fi
    sleep 0.1
done
if [ -z "$PORT" ]; then
    cat "$WORK/srv.log" >&2
    echo "FAIL: market server did not become ready" >&2
    exit 1
fi
MARKET_URL="http://127.0.0.1:$PORT/api/v1"
echo "== Live market server ready at $MARKET_URL (pubkey=$PUBKEY_HEX)"

# Helper to publish carts to live server
publish_cart() {
    "$NODE_BIN" - "$PORT" "$SEED_HEX" "$REPO_ROOT" "$1" <<'NODE'
const http = require('http');
const MC = require(process.argv[4] + '/tools/market/crypto.cjs');
const port = Number(process.argv[2]);
const seed = process.argv[3];
const mode = process.argv[5];

function makeBmp24(r, g, b) {
  const w = 24, h = 24, rb = 72;
  const buf = Buffer.alloc(54 + rb * h, 0);
  buf[0] = 0x42; buf[1] = 0x4d;
  buf.writeUInt32LE(buf.length, 2); buf.writeUInt32LE(54, 10); buf.writeUInt32LE(40, 14);
  buf.writeInt32LE(w, 18); buf.writeInt32LE(h, 22);
  buf.writeUInt16LE(1, 26); buf.writeUInt16LE(24, 28);
  for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
    const o = 54 + y * rb + x * 3;
    buf[o] = b; buf[o + 1] = g; buf[o + 2] = r;
  }
  return buf;
}

const bmp = makeBmp24(255, 169, 64);
let body;
if (mode === 'v1') {
  const src =
    '// @cart.version: 1.0.0\n// @cart.version_code: 100\n' +
    '@entry\nfn boot() -> i64 { save(0, 4242); return 1; }\n' +
    '@on_tick\nfn tick() { cls(4); color(14); cursor(8, 8); text("DEMO V1"); }\n';
  const meta = {
    kind: 'game', slug: 'demo-cart', title: 'Demo Cart', author: 'Ember', tag: 'ARCADE',
    version: '1.0.0', version_code: 100, min_runtime_version: 10000,
    source: src, sha256: MC.sha256Hex(src),
    icon_bmp_base64: bmp.toString('base64'), icon_sha256: MC.sha256Hex(bmp),
  };
  const s = MC.signCartMetaFull(meta, seed);
  body = JSON.stringify(Object.assign(meta, { pubkey: s.pubkey, signature: s.signature, meta_signature: s.meta_signature }));
} else if (mode === 'v2') {
  const src =
    '// @cart.version: 2.0.0\n// @cart.version_code: 200\n' +
    '@entry\nfn boot() -> i64 { let mut prev: i64 = load(0); save(1, prev + 1); return 1; }\n' +
    '@on_tick\nfn tick() { cls(15); color(0); cursor(8, 8); text("DEMO V2"); }\n';
  const meta = {
    kind: 'game', slug: 'demo-cart', title: 'Demo Cart', author: 'Ember', tag: 'ARCADE',
    version: '2.0.0', version_code: 200, min_runtime_version: 10000,
    source: src, sha256: MC.sha256Hex(src),
    icon_bmp_base64: bmp.toString('base64'), icon_sha256: MC.sha256Hex(bmp),
  };
  const s = MC.signCartMetaFull(meta, seed);
  body = JSON.stringify(Object.assign(meta, { pubkey: s.pubkey, signature: s.signature, meta_signature: s.meta_signature }));
} else if (mode === 'v3') {
  const src =
    '// @cart.version: 3.0.0\n// @cart.version_code: 300\n' +
    '@entry\nfn boot() -> i64 { return 1; }\n' +
    '@on_tick\nfn tick() { cls(9); }\n';
  const meta = {
    kind: 'game', slug: 'demo-cart', title: 'Demo Cart', author: 'Ember', tag: 'ARCADE',
    version: '3.0.0', version_code: 300, min_runtime_version: 10000,
    source: src, sha256: MC.sha256Hex(src),
    icon_bmp_base64: bmp.toString('base64'), icon_sha256: MC.sha256Hex(bmp),
  };
  const s = MC.signCartMetaFull(meta, seed);
  body = JSON.stringify(Object.assign(meta, { pubkey: s.pubkey, signature: s.signature, meta_signature: s.meta_signature }));
} else if (mode === 'v4_lb') {
  const src =
    '// @cart.version: 4.0.0\n// @cart.version_code: 400\n' +
    'global g_step: i64 = 0;\n' +
    '@entry\nfn boot() -> i64 { g_step = 0; return 1; }\n' +
    '@on_tick\nfn tick() {\n' +
    '  cls(1);\n' +
    '  if (g_step == 0 && lb_available() == 1) {\n' +
    '    if (lb_submit("linux1", 42000) == 1) { g_step = 1; }\n' +
    '  } else if (g_step == 1 && lb_status() == 2) {\n' +
    '    if (lb_my_rank() == 1 && lb_count() >= 1 && lb_score(0) == 42000) {\n' +
    '      trace("NATIVE_LB_OK");\n' +
    '      if (lb_fetch("main") == 1) { g_step = 2; }\n' +
    '    }\n' +
    '  } else if (g_step == 2 && lb_status() == 2) {\n' +
    '    if (lb_count() >= 1 && lb_score(0) == 42000 && lb_name_char(0, 0) == 76) {\n' +
    '      trace("NATIVE_LB_FETCH_OK");\n' +
    '      g_step = 3;\n' +
    '    }\n' +
    '  }\n' +
    '}\n';
  const meta = {
    kind: 'game', slug: 'demo-cart', title: 'Demo Cart', author: 'Ember', tag: 'ARCADE',
    version: '4.0.0', version_code: 400, min_runtime_version: 10000,
    source: src, sha256: MC.sha256Hex(src),
    icon_bmp_base64: bmp.toString('base64'), icon_sha256: MC.sha256Hex(bmp),
  };
  const s = MC.signCartMetaFull(meta, seed);
  body = JSON.stringify(Object.assign(meta, { pubkey: s.pubkey, signature: s.signature, meta_signature: s.meta_signature }));
} else if (mode === 'launcher_v130') {
  const src =
    '// @cart.version: 1.3.0\n// @cart.version_code: 130\n' +
    '@entry\nfn boot() -> i64 { trace("BOOTLOADER_V130_OK"); return 1; }\n' +
    '@on_tick\nfn tick() { cls(2); color(14); cursor(10, 10); text("BOOT V130"); }\n';
  const meta = {
    kind: 'bootloader', slug: 'launcher', title: 'Bootloader', author: 'Ember', tag: 'SYSTEM',
    version: '1.3.0', version_code: 130, min_runtime_version: 10200,
    source: src, sha256: MC.sha256Hex(src), icon_sha256: 'none',
  };
  const s = MC.signCartMetaFull(meta, seed);
  body = JSON.stringify(Object.assign(meta, { pubkey: s.pubkey, signature: s.signature, meta_signature: s.meta_signature }));
}

const req = http.request({
  hostname: '127.0.0.1', port, method: 'POST', path: '/api/v1/carts',
  headers: { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(body) },
}, (res) => {
  let d = '';
  res.on('data', (c) => { d += c; });
  res.on('end', () => {
    if (res.statusCode !== 200 && res.statusCode !== 201) {
      console.error('publish failed', res.statusCode, d);
      process.exit(1);
    }
  });
});
req.write(body);
req.end();
NODE
}

echo "== [1/8] Publish official demo-cart v1 & capture Market tab 24x24 icon render PPM"
publish_cart v1
run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --market-url "$MARKET_URL" --market-pubkey "$PUBKEY_HEX" \
    --ticks 10 --input "1:128,3:0" --dump-ppm "$WORK/market_tab.ppm" > "$WORK/step1.log"
grep -q "MARKET REFRESH count=1" "$WORK/step1.log"
python3 - "$WORK/market_tab.ppm" <<'PY'
import sys
data = open(sys.argv[1], "rb").read()
assert data.startswith(b"P6\n480 432\n255\n"), "unexpected PPM header"
body = data[len(b"P6\n480 432\n255\n"):]
assert len(body) == 480 * 432 * 3
colors = set(body[i:i+3] for i in range(0, len(body), 27))
assert len(colors) >= 6, f"expected rich market UI colors, got {len(colors)}"
PY
echo "  PASS: Market tab fetched & rendered with 24x24 icon"

echo "== [2/8] One-press START Install & Instant Launch + save slot write"
run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --market-url "$MARKET_URL" --market-pubkey "$PUBKEY_HEX" \
    --ticks 20 --input "1:128,3:0,6:64,8:0" > "$WORK/step2.log"
grep -q "MARKET INSTALL slug=demo-cart vc=100" "$WORK/step2.log"
grep -q "LAUNCH .*target=demo_cart" "$WORK/step2.log"
[ -f "$SCRIPTS_DIR/demo-cart.ember" ] && [ -f "$SCRIPTS_DIR/demo-cart.bmp" ] && [ -f "$SCRIPTS_DIR/demo-cart.epsav" ]
python3 - "$SCRIPTS_DIR/demo-cart.epsav" <<'PY'
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
assert len(data) == 276 and data[:4] == b"EPSV"
assert (zlib.crc32(data[:16] + data[20:]) & 0xFFFFFFFF) == struct.unpack("<I", data[16:20])[0]
assert struct.unpack("<64i", data[20:])[0] == 4242
PY
echo "  PASS: Installed demo-cart v1, launched, and wrote sibling .epsav slot 0=4242"

echo "== [3/8] Publish v2 update & verify save slot preserved across update"
publish_cart v2
run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --market-url "$MARKET_URL" --market-pubkey "$PUBKEY_HEX" \
    --ticks 20 --input "1:128,3:0,6:64,8:0" > "$WORK/step3.log"
grep -q "MARKET INSTALL slug=demo-cart vc=200" "$WORK/step3.log"
grep -q "DEMO V2" "$SCRIPTS_DIR/demo-cart.ember"
python3 - "$SCRIPTS_DIR/demo-cart.epsav" <<'PY'
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
assert len(data) == 276 and data[:4] == b"EPSV"
assert (zlib.crc32(data[:16] + data[20:]) & 0xFFFFFFFF) == struct.unpack("<I", data[16:20])[0]
slots = struct.unpack("<64i", data[20:])
assert slots[0] == 4242 and slots[1] == 4243, f"expected [4242, 4243], got {slots[:4]}"
PY
echo "  PASS: Upgraded to demo-cart v2 while preserving sibling .epsav slot 0=4242 -> slot 1=4243"

echo "== [4/8] Tampered hash on server rejected without modifying installed cart"
publish_cart v3
# Spin up a local MITM proxy that forwards /index.json intact but tampers /cart.ember in transit
"$NODE_BIN" - "$PORT" <<'NODE' > "$WORK/mitm.port" &
const http = require('http');
const upstreamPort = Number(process.argv[2]);
const srv = http.createServer((req, res) => {
  if (req.url.endsWith('/cart.ember')) {
    const body = Buffer.from('// @cart.version: 3.0.0\n// MITM TAMPERED BYTES\n@on_tick\nfn tick() { cls(9); }\n', 'utf8');
    res.writeHead(200, { 'Content-Type': 'text/plain; charset=utf-8', 'Content-Length': String(body.length) });
    res.end(body);
    return;
  }
  const ureq = http.request({ hostname: '127.0.0.1', port: upstreamPort, path: req.url, method: 'GET' }, (ures) => {
    const chunks = [];
    ures.on('data', (c) => chunks.push(c));
    ures.on('end', () => {
      const b = Buffer.concat(chunks);
      res.writeHead(ures.statusCode, { 'Content-Type': ures.headers['content-type'] || 'application/octet-stream', 'Content-Length': String(b.length) });
      res.end(b);
    });
  });
  ureq.end();
});
srv.listen(0, '127.0.0.1', () => { console.log(srv.address().port); });
NODE
MITM_PID=$!
for _ in $(seq 1 30); do [ -s "$WORK/mitm.port" ] && break; sleep 0.1; done
MITM_PORT="$(cat "$WORK/mitm.port")"
run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --market-url "http://127.0.0.1:$MITM_PORT/api/v1" --market-pubkey "$PUBKEY_HEX" \
    --ticks 16 --input "1:128,3:0,6:16,8:0" > "$WORK/step4.log" 2>&1
kill "$MITM_PID" 2>/dev/null || true
wait "$MITM_PID" 2>/dev/null || true
grep -q "MARKET REJECT idx=0 err=3" "$WORK/step4.log"
grep -q "DEMO V2" "$SCRIPTS_DIR/demo-cart.ember"
! grep -q "MITM TAMPERED" "$SCRIPTS_DIR/demo-cart.ember"
echo "  PASS: Tampered download rejected (err=3) and local v2 cart kept untouched"

echo "== [5/8] Official Ed25519 signed launcher bootloader self-update"
publish_cart launcher_v130
# Note: bootloader entry is sorted first (idx 0) in index.json!
run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --market-url "$MARKET_URL" --market-pubkey "$PUBKEY_HEX" \
    --ticks 20 --input "1:128,3:0,6:16,8:0" > "$WORK/step5.log"
grep -q "MARKET INSTALL_BOOTLOADER slug=launcher vc=130" "$WORK/step5.log"
grep -q "BOOTLOADER_V130_OK" "$WORK/step5.log"
[ -f "$SCRIPTS_DIR/launcher.ember" ] && [ ! -f "$SCRIPTS_DIR/launcher.booting" ]
echo "  PASS: Signed launcher v1.3.0 installed, booted cleanly, and cleared watchdog"

echo "== [6/8] Corrupted/trapping launcher.ember override triggers watchdog fallback to embedded launcher"
cat > "$SCRIPTS_DIR/launcher.ember" <<'EMBER'
// @cart.version: 1.4.0
// @cart.version_code: 140
@entry
fn boot() -> i64 { return 1; }
@on_tick
fn tick() { let mut z: i64 = 0; let mut x: i64 = 1 / z; cls(x); }
EMBER
run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --ticks 10 > "$WORK/step6.log" 2>&1
grep -q "BOOTLOADER FALLBACK" "$WORK/step6.log"
grep -q "DONE cart=launcher" "$WORK/step6.log"
[ -f "$SCRIPTS_DIR/launcher.ember.bad" ] && [ ! -f "$SCRIPTS_DIR/launcher.ember" ] && [ ! -f "$SCRIPTS_DIR/launcher.booting" ]
echo "  PASS: Trapping launcher.ember quarantined to launcher.ember.bad and recovered via embedded launcher"

echo "== [7/8] Live Global Scoreboard (lb_*) submit + fetch roundtrip against server.cjs"
publish_cart v4_lb
# Note: idx 0 is bootloader (launcher), idx 1 is demo-cart -> press DOWN (bit 3 = 8) then START (bit 6 = 64)
run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --market-url "$MARKET_URL" --market-pubkey "$PUBKEY_HEX" \
    --ticks 30 --input "1:128,3:0,6:8,8:0,10:64,12:0" > "$WORK/step7.log" 2>&1
grep -q "MARKET INSTALL slug=demo-cart vc=400" "$WORK/step7.log" || { cat "$WORK/step7.log"; exit 1; }
grep -q "NATIVE_LB_OK" "$WORK/step7.log" || { cat "$WORK/step7.log"; exit 1; }
grep -q "NATIVE_LB_FETCH_OK" "$WORK/step7.log" || { cat "$WORK/step7.log"; exit 1; }
"$NODE_BIN" - "$PORT" <<'NODE'
const http = require('http');
http.get('http://127.0.0.1:' + process.argv[2] + '/api/v1/leaderboards/demo-cart?board=main', (res) => {
  let d = '';
  res.on('data', (c) => { d += c; });
  res.on('end', () => {
    const doc = JSON.parse(d);
    if (!doc.ok || !Array.isArray(doc.entries) || doc.entries.length < 1 || doc.entries[0].tag !== 'LINUX1' || doc.entries[0].score !== 42000) {
      console.error('unexpected leaderboard response:', d);
      process.exit(1);
    }
  });
}).on('error', (e) => { console.error(e); process.exit(1); });
NODE
echo "  PASS: Native runtime submitted LINUX1=42000, verified rank #1 + fetch, and persisted on server"

echo "== [8/8] Local vs Market binary .epsav save isolation & local lb_available()==0 enforcement"
cat > "$SCRIPTS_DIR/local-only.ember" <<'EMBER'
@entry
fn boot() -> i64 {
    save(0, 7777);
    if (lb_available() == 0) { trace("LOCAL_LB_BLOCKED"); }
    return 1;
}
@on_tick
fn tick() { cls(3); }
EMBER
run_bin --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --market-url "$MARKET_URL" --market-pubkey "$PUBKEY_HEX" \
    --cart "$SCRIPTS_DIR/local-only.ember" --ticks 6 > "$WORK/step8.log" 2>&1
grep -q "LOCAL_LB_BLOCKED" "$WORK/step8.log"
python3 - "$SCRIPTS_DIR/local-only.epsav" "$SCRIPTS_DIR/demo-cart.epsav" <<'PY'
import struct, sys, zlib
for path, exp0, exp1 in [(sys.argv[1], 7777, 0), (sys.argv[2], 4242, 4243)]:
    data = open(path, "rb").read()
    assert len(data) == 276 and data[:4] == b"EPSV", f"bad header in {path}"
    assert (zlib.crc32(data[:16] + data[20:]) & 0xFFFFFFFF) == struct.unpack("<I", data[16:20])[0], f"bad crc in {path}"
    slots = struct.unpack("<64i", data[20:])
    assert slots[0] == exp0 and slots[1] == exp1, f"{path}: expected [{exp0},{exp1}], got {slots[:2]}"
PY
echo "  PASS: Local cart isolated in local-only.epsav (7777), lb_available()==0, demo-cart.epsav untouched (4242,4243)"

echo "test_market_live: PASS"

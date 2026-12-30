#!/usr/bin/env bash
# tools/stage_handheld.sh - add the files of "Export for handheld" to a staged site.
#
#   tools/stage_handheld.sh REPO_ROOT SITE_DIR
#
# Writes SITE_DIR/handheld/kit.json: the launchers, the README and the helper files the zip holds (from tools/arkos and tools/ans13), as text
# or base64. Always.
# Then the program (ember_pocket_arkos with runtime.json, built by CI from a tagged source: tools/build_handheld_runtime.sh). It comes from
#   $EMBER_HANDHELD_RUNTIME_DIR                           a folder holding both files, or
#   $EMBER_HANDHELD_RUNTIME_URL/{runtime.json,ember_pocket_arkos}      default: the latest release of the repository on GitHub
# and is copied only when the size, the SHA-256 and the ELF header (AArch64) match runtime.json. Anything else (no release with the program
# yet, a cut download, a web page where the file should be) leaves the program OUT and prints a warning: the deploy does not fail, and the
# page tells the visitor that the export is not available yet. $EMBER_HANDHELD_REQUIRE=1 turns that warning into a failure.
# The files are copied AFTER the site was staged, so they are in neither the content hash nor the service worker's precache (10 MB).
set -euo pipefail
[ $# -eq 2 ] || { sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//' >&2; exit 2; }
ROOT="$1"; SITE="$2"
[ -d "$SITE" ] || { echo "::error::no site folder $SITE" >&2; exit 1; }
OUT="$SITE/handheld"
[ ! -e "$OUT" ] || { echo "::error::$OUT exists already" >&2; exit 1; }
mkdir -p "$OUT"
MARKET_URL="${EMBER_MARKET_URL:-https://ember.segfault.site/api/v1}"

python3 -I - "$ROOT" "$OUT/kit.json" "$MARKET_URL" <<'PY'
import base64, json, re, sys
root, out, market = sys.argv[1:4]
if market and not re.fullmatch(r'https?://[A-Za-z0-9._:/-]+', market):
    sys.exit('error: EMBER_MARKET_URL contains disallowed characters')
files = [
    ('ports/Ember Pocket.sh', 'tools/arkos/Ember Pocket.sh'),
    ('ports_scripts/Ember Pocket.sh', 'tools/ans13/Ember Pocket.sh'),
    ('ports/emberpocket/README.txt', 'tools/arkos/README.txt'),
    ('ports/emberpocket/THIRD_PARTY_NOTICES.txt', 'THIRD_PARTY_NOTICES.txt'),
    ('ports/emberpocket/pad_lib.sh', 'tools/ans13/pad_lib.sh'),
    ('ports/emberpocket/es_restore.sh', 'tools/ans13/es_restore.sh'),
    ('ports/emberpocket/gamecontrollerdb.txt', 'tools/ans13/gamecontrollerdb.txt'),
    ('ports/emberpocket/emberpocket.gptk', 'tools/ans13/emberpocket.gptk'),
    ('ports/images/Ember Pocket-image.png', 'tools/arkos/ember_pocket.png'),
]
kit = {'format': 1, 'files': []}
for dest, src in files:
    data = open(root + '/' + src, 'rb').read()
    if dest.endswith('.sh'):
        data = data.replace(b'__DEFAULT_MARKET_URL__', market.encode())
        if b'\r' in data:
            sys.exit('error: %s has carriage returns' % src)
    try:
        if dest.endswith('.png'):
            raise UnicodeDecodeError('x', b'', 0, 1, 'binary')
        kit['files'].append({'path': dest, 'text': data.decode('utf-8')})
    except UnicodeDecodeError:
        kit['files'].append({'path': dest, 'b64': base64.b64encode(data).decode()})
kit['defaultIcon'] = base64.b64encode(open(root + '/tools/arkos/default_icon.bmp', 'rb').read()).decode()
# the pictures of the ready-made games: console/carts/<id>.bmp, or <id>/icon.bmp
import glob, os
icons = {}
for f in sorted(glob.glob(root + '/console/carts/*.bmp')) + sorted(glob.glob(root + '/console/carts/*/icon.bmp')):
    gid = os.path.basename(os.path.dirname(f)) if f.endswith('/icon.bmp') else os.path.basename(f)[:-4]
    d = open(f, 'rb').read()
    if len(d) <= 8192 and d[:2] == b'BM':
        icons.setdefault(gid, base64.b64encode(d).decode())
kit['icons'] = icons
with open(out, 'w') as f:
    json.dump(kit, f, separators=(',', ':'))
print('handheld/kit.json: %d files, %d pictures' % (len(kit['files']), len(kit['icons'])), file=sys.stderr)
PY

skip() {
    echo "::warning::handheld program left out of the site: $1"
    [ -z "${EMBER_HANDHELD_REQUIRE:-}" ] || exit 1
    exit 0
}
SRC="${EMBER_HANDHELD_RUNTIME_DIR:-}"
DL_TMP=""
if [ -z "$SRC" ]; then
    BASE="${EMBER_HANDHELD_RUNTIME_URL:-https://github.com/ConnorBP/ember-lang/releases/latest/download}"
    case "$BASE" in
        https://*) ;;
        *) skip "EMBER_HANDHELD_RUNTIME_URL must use https://" ;;
    esac
    DL_TMP="$(mktemp -d "${TMPDIR:-/tmp}/ember_handheld_rt.XXXXXX")"
    trap 'rm -rf -- "$DL_TMP"' EXIT INT TERM
    SRC="$DL_TMP"
    curl -fsSL --retry 3 --retry-delay 2 --max-time 120 -o "$SRC/runtime.json" "$BASE/runtime.json" || skip "no runtime.json at $BASE (no release carries it yet)"
    curl -fsSL --retry 3 --retry-delay 2 --max-time 300 --max-filesize 26214400 -o "$SRC/ember_pocket_arkos" "$BASE/ember_pocket_arkos" || skip "no ember_pocket_arkos at $BASE"
fi
[ -f "$SRC/runtime.json" ] && [ -f "$SRC/ember_pocket_arkos" ] || skip "$SRC holds no runtime"
if python3 -I - "$SRC" <<'PY'
import hashlib, json, os, re, sys
d = sys.argv[1]
try:
    m = json.load(open(os.path.join(d, 'runtime.json')))
except Exception:
    print('runtime.json is not JSON'); sys.exit(1)
b = open(os.path.join(d, 'ember_pocket_arkos'), 'rb').read()
ok = (isinstance(m, dict) and m.get('format') == 1 and m.get('file') == 'ember_pocket_arkos' and m.get('arch') == 'aarch64'
      and isinstance(m.get('size'), int) and 1000000 <= m['size'] <= 25 * 1024 * 1024 and isinstance(m.get('sha256'), str) and re.fullmatch(r'[0-9a-f]{64}', m['sha256']))
if not ok:
    print('runtime.json is not a valid manifest'); sys.exit(1)
if len(b) != m['size']:
    print('size %d, manifest says %d' % (len(b), m['size'])); sys.exit(1)
if hashlib.sha256(b).hexdigest() != m['sha256']:
    print('the SHA-256 does not match the manifest'); sys.exit(1)
if not (b[:4] == b'\x7fELF' and b[4] == 2 and b[5] == 1 and b[18:20] == b'\xb7\x00'):
    print('not an AArch64 ELF program'); sys.exit(1)
PY
then
    cp "$SRC/ember_pocket_arkos" "$OUT/ember_pocket_arkos"
    cp "$SRC/runtime.json" "$OUT/runtime.json"
    echo "handheld program staged: $(wc -c < "$OUT/ember_pocket_arkos") bytes"
else
    skip "the program in $SRC failed its check"
fi

#!/usr/bin/env bash
# Stage the Ember Pocket site: the single staging rule used by every deploy workflow.
#
# usage: tools/stage_console_site.sh <REPO_ROOT> <OUT_DIR>
#
# Copies everything under <REPO_ROOT>/web/console/ except dev/, README.md and dotfiles into <OUT_DIR>
# (a new file is served automatically), then fails loudly if index.html points at a file that is not
# staged (root-absolute refs and refs escaping the site included) or if a generated module is missing.
# Prints the sorted list of staged files at the end. OUT_DIR must not exist or must be empty.
set -euo pipefail

if [ "$#" -ne 2 ]; then
  echo "usage: $0 <REPO_ROOT> <OUT_DIR>" >&2
  exit 2
fi
root=$1
out=$2
src="$root/web/console"

if [ ! -f "$src/index.html" ]; then
  echo "::error::$src/index.html not found" >&2
  exit 1
fi
if [ -e "$out" ] && { [ ! -d "$out" ] || [ -n "$(ls -A "$out")" ]; }; then
  echo "::error::OUT_DIR '$out' exists and is not an empty directory" >&2
  exit 1
fi
mkdir -p "$out"
out=$(cd "$out" && pwd)

# Everything under web/console/ except dev/, README.md and dotfiles.
(cd "$src" && find . -type f ! -path './dev/*' ! -path './README.md' ! -path '*/.*' -print0) |
  while IFS= read -r -d '' f; do
    mkdir -p "$out/$(dirname "$f")"
    cp "$src/$f" "$out/$f"
  done

# Fail loudly if index.html points at a file that is not staged, or a module is missing.
python3 - "$out" <<'PY'
import os, re, sys
from urllib.parse import urlparse
site = os.path.abspath(sys.argv[1])
html = open(os.path.join(site, 'index.html'), encoding='utf-8').read()
missing = [m for m in ('ember_console.js', 'ember_console_js.js') if not os.path.isfile(os.path.join(site, m))]
for ref in re.findall(r'(?:src|href)\s*=\s*["\']([^"\']*)["\']', html, re.I):
    u = urlparse(ref)
    if ref.startswith('/') and not ref.startswith('//'):
        missing.append(ref + ' (root-absolute; breaks subpath hosting)')
        continue
    if not ref or u.scheme or u.netloc or ref.startswith('#') or not u.path:
        continue
    p = os.path.normpath(os.path.join(site, u.path))
    if not ((p + os.sep).startswith(site + os.sep) and os.path.isfile(p)):
        missing.append(ref + ' (outside the site or missing)')
if missing:
    for m in missing:
        print('::error::missing from the staged site: ' + m)
    sys.exit(1)
PY

(cd "$out" && find . -type f | LC_ALL=C sort)

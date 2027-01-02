#!/usr/bin/env bash
# Stage the Ember Pocket site: the single staging rule used by every deploy workflow.
#
# usage: tools/stage_console_site.sh <REPO_ROOT> <OUT_DIR>
#
# Copies everything under <REPO_ROOT>/web/console/ except dev/, README.md and dotfiles into <OUT_DIR>
# (a new file is served automatically), stamps its script and stylesheet URLs with ?v=<content hash> (a host's
# cache TTL can then never pair a new page with old scripts), then fails loudly if index.html points at a file
# that is not staged (root-absolute refs and refs escaping the site included) or if a generated module is
# missing. Prints the sorted list of staged files at the end. OUT_DIR must not exist or must be empty.
# The staged site, and only it, has the program in two halves beside ember_console.js (tools/pwa/stage_program.py) and is also a Progressive Web App (tools/pwa/stage_pwa.py): the manifest, the icons, the
# head tags and a registration script in index.html, and sw.js with the content hash as its version.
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

# A check may stage the site with a web module it has just built (EMBER_WEB_MODULE_DIR): here, so that everything below is made from that one.
if [ -n "${EMBER_WEB_MODULE_DIR:-}" ]; then cp "$EMBER_WEB_MODULE_DIR/ember_console.js" "$out/ember_console.js"; fi

# The page's scripts and styles without their comments and indentation: a third of their weight over the line (tools/pwa/thin_scripts.py). Before anything takes a length or
# a hash of them: the agent kit's manifest lists some.
pwa=$(cd "$(dirname "$0")/pwa" && pwd)
python3 -I "$pwa/thin_scripts.py" "$out"

# The agent kit's manifest and skills (tools/agent_kit/): before the hash is taken, so the stamp covers them. The kit's files are
# not part of the offline store (tools/pwa/stage_pwa.py leaves agent/ and admin/ out of the precache list).
if [ -f "$src/agent/ember-kit.mjs" ] && [ -d "$root/ai-skills" ]; then   # (the small fake sites of the staging tests have no kit)
  python3 -I "$(cd "$(dirname "$0")/agent_kit" && pwd)/stage_agent_kit.py" "$root" "$out"
fi

# The page's scripts in two files instead of 46 (tools/pwa/join_scripts.py): after the kit's manifest, which lists some of them as they are.
python3 -I "$pwa/join_scripts.py" "$out"

# The program in two halves and the start script in the page's head: a smaller download, compiled while it arrives (tools/pwa/stage_program.py).
python3 -I "$pwa/stage_program.py" "$out"

# The PWA parts go in before the hash is taken, so that the version of the service worker (the hash) covers them.
python3 -I "$pwa/stage_pwa.py" before "$out"
python3 -I "$pwa/thin_scripts.py" "$out" pwa_install.js

# Stamp every local script and stylesheet URL with a hash of the staged files. The hash also goes into
# <meta name="ember-build">, which app.js's loadScript appends to the lazily loaded files.
python3 - "$out" <<'PY'
import hashlib, os, re, sys
from html.parser import HTMLParser
from urllib.parse import urlparse

LINK_RELS = {'stylesheet', 'preload', 'modulepreload'}

def local(ref):
    u = urlparse(ref)
    return bool(ref) and not (u.scheme or u.netloc or ref.startswith(('/', '#')))

class Refs(HTMLParser):
    """Every script src and every stylesheet/preload/modulepreload link href, as (offset, raw tag, attribute, value)."""
    def __init__(self, html):
        super().__init__(convert_charrefs=False)
        self.html = html
        self.line_starts = [0] + [m.end() for m in re.finditer('\n', html)]
        self.found = []
        self.meta_build = []
        self.feed(html)
        self.close()

    def handle_starttag(self, tag, attrs):
        a = dict(attrs)
        name = None
        if tag == 'script' and a.get('src') is not None:
            name = 'src'
        elif tag == 'link' and a.get('href') is not None and LINK_RELS & set((a.get('rel') or '').lower().split()):
            name = 'href'
        elif tag == 'meta' and a.get('name') == 'ember-build':
            self.meta_build.append(a.get('content'))
        if name:
            line, col = self.getpos()
            self.found.append((self.line_starts[line - 1] + col, self.get_starttag_text(), name, a[name]))

site = os.path.abspath(sys.argv[1])
index = os.path.join(site, 'index.html')
h = hashlib.sha256()
for dirpath, dirs, files in os.walk(site):
    dirs.sort()
    for name in sorted(files):
        path = os.path.join(dirpath, name)
        h.update(os.path.relpath(path, site).encode() + b'\0' + open(path, 'rb').read() + b'\0')
stamp = h.hexdigest()[:10]

html = open(index, encoding='utf-8').read()
for offset, raw, name, value in sorted(Refs(html).found, reverse=True):
    if local(value):
        attr = re.compile(r'(?<![\w-])(' + name + r'\s*=\s*)(?:"[^"]*"|\'[^\']*\'|[^\s"\'>]+)', re.I)
        stamped = attr.sub(lambda m: m.group(1) + '"' + value + '?v=' + stamp + '"', raw, count=1)
        html = html[:offset] + stamped + html[offset + len(raw):]
html = re.sub(r'(<meta\s+charset\b[^>]*>)', lambda m: m.group(1) + '\n<meta name="ember-build" content="' + stamp + '">', html, count=1, flags=re.I)
open(index, 'w', encoding='utf-8').write(html)

# Verified with a fresh parse, not with the stamping code: every local reference is exactly <path>?v=<stamp> and exists.
checked = Refs(open(index, encoding='utf-8').read())
bad = []
count = 0
for _, _, _, value in checked.found:
    if not local(value):
        continue
    count += 1
    path, _, query = value.partition('?')
    if query != 'v=' + stamp or not os.path.isfile(os.path.join(site, path)):
        bad.append(value)
if checked.meta_build != [stamp] or count == 0:
    bad.append('(build stamp meta or script references missing)')
if bad:
    for b in bad:
        print('::error::unstamped or missing script/style reference in the staged index.html: ' + b)
    sys.exit(1)
print('stamped ' + str(count) + ' script/style references with v=' + stamp, file=sys.stderr)

# Also stamp standalone subpages (e.g. admin/index.html) when present so their local scripts/styles match the build stamp.
admin_index = os.path.join(site, 'admin', 'index.html')
if os.path.isfile(admin_index):
    ahtml = open(admin_index, encoding='utf-8').read()
    for offset, raw, name, value in sorted(Refs(ahtml).found, reverse=True):
        if local(value):
            attr = re.compile(r'(?<![\w-])(' + name + r'\s*=\s*)(?:"[^"]*"|\'[^\']*\'|[^\s"\'>]+)', re.I)
            stamped = attr.sub(lambda m: m.group(1) + '"' + value + '?v=' + stamp + '"', raw, count=1)
            ahtml = ahtml[:offset] + stamped + ahtml[offset + len(raw):]
    ahtml = re.sub(r'(<meta\s+charset\b[^>]*>)', lambda m: m.group(1) + '\n<meta name="ember-build" content="' + stamp + '">', ahtml, count=1, flags=re.I)
    open(admin_index, 'w', encoding='utf-8').write(ahtml)
    achecked = Refs(open(admin_index, encoding='utf-8').read())
    abad = []
    for _, _, _, value in achecked.found:
        if not local(value):
            continue
        path, _, query = value.partition('?')
        if query != 'v=' + stamp or not os.path.isfile(os.path.join(site, 'admin', path)):
            abad.append(value)
    if achecked.meta_build != [stamp]:
        abad.append('(build stamp meta missing)')
    if abad:
        for b in abad:
            print('::error::unstamped or missing script/style reference in the staged admin/index.html: ' + b)
        sys.exit(1)
PY

# The service worker's version is the stamp, its precache list every staged file but the fallback module and the folders agent/ and admin/. It fails on a file that the public host would answer with a redirect.
python3 -I "$pwa/stage_pwa.py" after "$out"

# Fail loudly if index.html points at a file that is not staged, or a module is missing.
python3 - "$out" <<'PY'
import os, re, sys
from urllib.parse import urlparse
site = os.path.abspath(sys.argv[1])
missing = [m for m in ('ember_console.js', 'ember_console_js.js') if not os.path.isfile(os.path.join(site, m))]
for page_rel in ('index.html', 'admin/index.html'):
    page_path = os.path.join(site, page_rel)
    if not os.path.isfile(page_path):
        continue
    page_dir = os.path.dirname(page_path)
    phtml = open(page_path, encoding='utf-8').read()
    for ref in re.findall(r'(?:src|href)\s*=\s*["\']([^"\']*)["\']', phtml, re.I):
        u = urlparse(ref)
        if ref.startswith('/') and not ref.startswith('//'):
            missing.append(page_rel + ': ' + ref + ' (root-absolute; breaks subpath hosting)')
            continue
        if not ref or u.scheme or u.netloc or ref.startswith('#') or not u.path:
            continue
        p = os.path.normpath(os.path.join(page_dir, u.path))
        inside = (p == site) or (p + os.sep).startswith(site + os.sep)
        ok_target = os.path.isfile(p) or (u.path.endswith('/') and os.path.isfile(os.path.join(p, 'index.html')))
        if not (inside and ok_target):
            missing.append(page_rel + ': ' + ref + ' (outside the site or missing)')
if missing:
    for m in missing:
        print('::error::missing from the staged site: ' + m)
    sys.exit(1)
PY

# The list of the files the web app itself needs, for "ember-kit.mjs live": the last step, so that every length and hash is that of the file as served
# (it is not covered by the stamp: it carries the stamp of its page instead). The small fake sites of the staging tests have no live page.
if [ -f "$out/agent/live_page.js" ]; then
  python3 -I "$(cd "$(dirname "$0")/agent_kit" && pwd)/stage_live_manifest.py" "$out"
fi

python3 -I "$pwa/stage_pwa.py" check "$out"

(cd "$out" && find . -type f | LC_ALL=C sort)

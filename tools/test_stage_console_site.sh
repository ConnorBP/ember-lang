#!/usr/bin/env bash
# Tests tools/stage_console_site.sh on small fake sites: every script and stylesheet tag form gets stamped, and a
# broken reference fails the staging.
#   tools/test_stage_console_site.sh
set -euo pipefail

here=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
export EMBER_WORKER=on   # (the cases below are about the worker's list; the case "off" says so itself)
trap 'rm -rf "$work"' EXIT
failures=0

# fake_site <name> <body of index.html after the charset meta>
fake_site() {
  local dir="$work/$1/web/console"
  mkdir -p "$dir"
  touch "$dir/ember_console.js" "$dir/ember_console_js.js" "$dir/a.js" "$dir/b.js" "$dir/c.css" "$dir/d.css" "$dir/e.js"
  printf '<!DOCTYPE html>\n<html>\n<head>\n<meta charset="utf-8">\n%s\n</head>\n<body></body>\n</html>\n' "$2" > "$dir/index.html"
}

# expect <name> <pass|fail> <stderr pattern>
expect() {
  local status=pass
  bash "$here/stage_console_site.sh" "$work/$1" "$work/$1/out" > "$work/$1.out" 2> "$work/$1.err" || status=fail
  if [ "$status" != "$2" ] || ! grep -qF -- "$3" "$work/$1.out" "$work/$1.err"; then
    echo "FAIL $1: expected $2 matching '$3'"
    cat "$work/$1.out" "$work/$1.err"
    failures=$((failures + 1))
  fi
}

fake_site forms '<link href="c.css" rel="stylesheet">
<link rel=preload as=script href=e.js>
<link href=d.css rel="stylesheet preload">
<script src=a.js></script>
<script defer src='"'"'b.js'"'"'></script>
<link rel="icon" href="a.js">
<script src="https://example.com/x.js"></script>'
expect forms pass 'stamped 5 script/style references'
stamp=$(sed -n 's/.*name="ember-build" content="\([0-9a-f]*\)".*/\1/p' "$work/forms/out/index.html")
for ref in 'href="c.css?v=' 'href="e.js?v=' 'href="d.css?v=' 'src="a.js?v=' 'src="b.js?v='; do
  grep -q "$ref$stamp\"" "$work/forms/out/index.html" || { echo "FAIL forms: $ref$stamp not in the staged index.html"; failures=$((failures + 1)); }
done
grep -q 'rel="icon" href="a.js">' "$work/forms/out/index.html" || { echo "FAIL forms: an icon link was changed"; failures=$((failures + 1)); }
grep -q 'src="https://example.com/x.js"' "$work/forms/out/index.html" || { echo "FAIL forms: a remote script was changed"; failures=$((failures + 1)); }
grep -q '^<meta charset="utf-8">$' "$work/forms/out/index.html" && [ "$(sed -n 5p "$work/forms/out/index.html")" = "<meta name=\"ember-build\" content=\"$stamp\">" ] ||
  { echo "FAIL forms: the build meta is not right after the charset meta"; failures=$((failures + 1)); }

# the PWA parts of the staged site (tools/pwa/): head tags, the registration script, the manifest and icons, a worker whose version is the stamp
for part in '<link rel="manifest" href="manifest.webmanifest">' '<link rel="apple-touch-icon" href="icons/apple-touch-icon.png">' "navigator.serviceWorker.register('sw.js')"; do
  grep -qF -- "$part" "$work/forms/out/index.html" || { echo "FAIL forms: $part is not in the staged index.html"; failures=$((failures + 1)); }
done
[ -f "$work/forms/out/manifest.webmanifest" ] && [ -f "$work/forms/out/icons/icon-512.png" ] || { echo "FAIL forms: the manifest or an icon is not staged"; failures=$((failures + 1)); }
grep -qF "const VERSION = '$stamp';" "$work/forms/out/sw.js" && grep -qF "\"a.js?v=$stamp\"" "$work/forms/out/sw.js" && grep -qF '"./"' "$work/forms/out/sw.js" ||
  { echo "FAIL forms: sw.js lacks the stamp as its version, or a stamped script or the page in its precache"; failures=$((failures + 1)); }
grep -qF '"ember_console_js.js?v=' "$work/forms/out/sw.js" && { echo "FAIL forms: the fallback module is in the precache"; failures=$((failures + 1)); }
node --check "$work/forms/out/sw.js" 2> /dev/null || echo "note: no node, sw.js not syntax checked"

# What the public host answers with a redirect may not be in the worker's list: with one such file no visitor gets the worker. A page in a folder, a page beside the first one, a file of the host's own
for page in help/index.html help.html deep/er/index.html _headers; do
  name=bent_$(echo "$page" | tr '/.' '__')
  fake_site "$name" '<script src="a.js"></script>'
  mkdir -p "$(dirname "$work/$name/web/console/$page")"
  echo '<!DOCTYPE html><title>another page</title>' > "$work/$name/web/console/$page"
  expect "$name" fail "$page would be in the worker's list"
done
# control: the same pages in the folders that are kept out of the list
fake_site apart '<script src="a.js"></script>'
mkdir -p "$work/apart/web/console/admin" "$work/apart/web/console/agent"
printf '<!DOCTYPE html>\n<meta charset="utf-8">\n<title>admin</title>\n' > "$work/apart/web/console/admin/index.html"
echo '<!DOCTYPE html><title>login</title>' > "$work/apart/web/console/agent/login.html"
expect apart pass 'admin/index.html'
grep -qE '"(admin|agent)/' "$work/apart/out/sw.js" && { echo "FAIL apart: admin/ or agent/ is in the worker's list"; failures=$((failures + 1)); }

fake_site ownsw '<script src="a.js"></script>'
touch "$work/ownsw/web/console/sw.js"
expect ownsw fail 'holds sw.js'

# without the worker (tools/pwa/worker_mode): a sw.js that takes itself out, a page that registers none, and still a stop for what would keep the worker from the visitors once it is on
fake_site off '<script src="a.js"></script>'
EMBER_WORKER=off expect off pass 'OFF, it clears its store'
grep -qF 'registration.unregister()' "$work/off/out/sw.js" && ! grep -qF 'PRECACHE' "$work/off/out/sw.js" && grep -qF "const WORKER = 'off';" "$work/off/out/index.html" ||
  { echo "FAIL off: sw.js is not the one that takes itself out, or the page registers a worker"; failures=$((failures + 1)); }
fake_site offlist '<script src="a.js"></script>'
mkdir -p "$work/offlist/web/console/sub"; echo '<!DOCTYPE html>' > "$work/offlist/web/console/sub/index.html"
EMBER_WORKER=off expect offlist fail "would be in the worker's list"
fake_site word '<script src="a.js"></script>'
EMBER_WORKER=of expect word fail 'EMBER_WORKER says "of": on or off'

fake_site missing '<script src="nope.js"></script>'
expect missing fail 'nope.js'

fake_site together '<script src="a.js"></script>
<script src="b.js"></script>'
printf '(function () {\n"use strict";\n})();\n' | tr '"' "'" > "$work/together/web/console/a.js"
expect together pass 'b.js holds 2 scripts'

fake_site open '<script src="a.js"></script>
<script src="b.js"></script>'
echo 'const free = 1;' > "$work/open/web/console/a.js"
expect open fail 'a.js cannot stand in one file'

fake_site query '<script src="a.js?x=1"></script>'
expect query fail 'a.js?x=1'

fake_site nocharset '<script src="a.js"></script>'
sed -i.bak '/charset/d' "$work/nocharset/web/console/index.html"
expect nocharset fail 'build stamp meta'

[ "$failures" -eq 0 ] && echo "stage_console_site: all cases pass"
exit "$failures"

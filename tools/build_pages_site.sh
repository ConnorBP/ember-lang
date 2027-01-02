#!/usr/bin/env bash
# Build the Ember Pocket site (web/console/) for Cloudflare Pages: https://ember.segfault.site
#
# usage: tools/build_pages_site.sh [OUT_DIR]      OUT_DIR defaults to _site; it must not exist or must be empty.
#
# Cloudflare Pages Git build settings for the ember-lang project (dashboard > Workers & Pages > ember-lang >
# Settings > Build):
#   Framework preset: None              Build command: bash tools/build_pages_site.sh _site
#   Build output directory: _site       Root directory: (blank, the repository root)
#   Production branch: master           Environment variable: NODE_VERSION=20 (the version CI checks with)
# Manual deploy of a local build:  npx wrangler pages deploy <OUT_DIR> --project-name=ember-lang --branch=<name>
# (--branch=master is production; any other name is a preview at <name>.ember-lang.pages.dev).
#
# IN A HURRY: the offline worker (sw.js) is broken, visitors see an old page, an error or nothing at all.
#   1. Write off into tools/pwa/worker_mode, nothing else, and push that to master. Cloudflare builds and publishes it (up to 20 minutes). Every visitor's browser then
#      gets a sw.js that clears what the worker has kept and takes itself out; saves stay. It helps whatever is wrong with the worker.
#   2. Quicker: dashboard > Workers & Pages > ember-lang > Deployments > "Rollback to this deployment", but only to one that helps. Look at its sw.js first:
#        curl -s https://<deployment>.ember-lang.pages.dev/sw.js | grep -e '^const VERSION' -e '"admin/index.html"'
#      One line, const VERSION: good. No line: it has no worker file, NO. Also a line with "admin/index.html": NO. That is a version from before the repair of 2027-01-02:
#      no browser can install its worker, and the broken one stays with everybody who has it.
#   3. See that it worked:  HS=/usr/bin/chromium node tools/page_check/live_worker_check.mjs     (from a tree whose worker_mode says what the site is meant to be)
#      A visitor is free of the old worker at the first or second visit. Only one that never answers the page holds them longer: not free after five visits in three
#      minutes, free at the first visit six minutes later (the browser waits for its answer that long).
#   Never take sw.js away: then everybody keeps the worker they have, for good. This script stops when the site has none.
#   EMBER_WORKER=on or off in the environment wins over the file: for trials, not for the settings of the public build, where nobody would look for it.
#
# Steps, all of which must pass:
#   1. tools/check_console_web.sh with CONSOLE_WEB_DEPLOY_CHECK: static checks on the page files, the node ABI test on
#      both committed modules against console/tests/golden.txt, the stale-embed and build-input stamp checks and the
#      quick page tests. The long tests are ci.yml's. No Emscripten is needed: the generated modules are committed.
#   2. tools/stage_console_site.sh: web/console/ minus dev/, README.md and dotfiles; index.html refs checked, and
#      its script and stylesheet URLs stamped with ?v=<content hash>. The staged site is a Progressive Web App (manifest,
#      icons, sw.js with the hash as its version: tools/pwa/); web/console/ itself never registers a worker.
#   2b. tools/stage_handheld.sh: OUT_DIR/handheld/ (kit.json, and ember_pocket_arkos + runtime.json when the latest release has them and they
#      match their checksum), for "Export for handheld" in the Share menu. Added after staging: not in the content hash, not precached.
#   2c. OUT_DIR/404.html (tools/pages_404.html), after staging too: what the host answers for an address that is not there.
#   3. OUT_DIR/_headers, written after staging so the reference check never sees it. Conservative on purpose:
#      no CSP for the main page (its inline handlers are not audited for one; its fonts are its own files, fonts.css); the admin pages (own scripts
#      only, no inline handlers) get a CSP and may not be framed. The page and code
#      files are always revalidated; the stamp (not these headers) keeps a new page from loading cached old scripts
#      on a host whose cache TTL overrides max-age. sw.js is covered by the /*.js rule (Pages joins the values of every
#      matching rule with a comma, so it gets no rule of its own); the manifest gets its type and the same revalidation.
set -euo pipefail

if [ "$#" -gt 1 ]; then
  echo "usage: $0 [OUT_DIR]" >&2
  exit 2
fi
root=$(cd "$(dirname "$0")/.." && pwd)
out=${1:-_site}

# a Pages build may take 20 minutes; playing every game to its ending takes longer and is ci.yml's work, for every push and pull request
CONSOLE_WEB_DEPLOY_CHECK=1 bash "$root/tools/check_console_web.sh" "$root"
bash "$root/tools/stage_console_site.sh" "$root" "$out"
if [ -d "$root/market/carts" ]; then
  node "$root/tools/market/build_index.cjs" --carts-dir "$root/market/carts" --out "$out/api/v1"
fi

# "Export for handheld": the launcher kit, and the program from the latest release (left out with a warning when there is none: never fails the build)
bash "$root/tools/stage_handheld.sh" "$root" "$out"

# an address that is not there: an honest 404, and a page that leads to the start page (without this file the host answers every address with the start page)
cp "$root/tools/pages_404.html" "$out/404.html"

cat > "$out/_headers" <<'HEADERS'
/*
  X-Content-Type-Options: nosniff
  Referrer-Policy: strict-origin-when-cross-origin
  Permissions-Policy: camera=(), microphone=(), geolocation=()
/
  Cache-Control: public, max-age=0, must-revalidate
/index.html
  Cache-Control: public, max-age=0, must-revalidate
/*.js
  Cache-Control: public, max-age=0, must-revalidate
/*.css
  Cache-Control: public, max-age=0, must-revalidate
/*.wasm
  ! Content-Type
  Content-Type: application/wasm
  Cache-Control: public, max-age=0, must-revalidate
/manifest.webmanifest
  ! Content-Type
  Content-Type: application/manifest+json
  Cache-Control: public, max-age=0, must-revalidate
/handheld/*
  Cache-Control: public, max-age=0, must-revalidate
/carts/*.ember
  ! Content-Type
  Content-Type: text/plain; charset=utf-8
/examples/*.ember
  ! Content-Type
  Content-Type: text/plain; charset=utf-8
/api/*
  Access-Control-Allow-Origin: *
  Cache-Control: no-store
/admin
  X-Frame-Options: DENY
  Content-Security-Policy: default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'
/admin/*
  X-Frame-Options: DENY
  Content-Security-Policy: default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; base-uri 'none'; form-action 'self'; frame-ancestors 'none'
/agent/login
  X-Frame-Options: DENY
  Content-Security-Policy: frame-ancestors 'none'
/agent/login.html
  X-Frame-Options: DENY
  Content-Security-Policy: frame-ancestors 'none'
HEADERS
# whoever has the offline worker keeps it until the site gives another: never publish a site without sw.js
python3 -I "$(cd "$(dirname "$0")/pwa" && pwd)/stage_pwa.py" check "$out"

echo "built the site in $out (with _headers)"

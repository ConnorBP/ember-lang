#!/usr/bin/env python3
"""Writes SITE/agent/live_manifest.json: the files the web app itself needs, for `node ember-kit.mjs live` (called by
tools/stage_console_site.sh as its LAST step, after the page is stamped and the service worker is made, so that every length and
SHA-256 is that of the file as served).

  stage_live_manifest.py SITE_DIR

The list is a second one beside agent/manifest.json (which lists only what the kit itself needs): the kit fetches it only when `live`
is used. It is not part of agent/manifest.json (that file is made before the page is stamped, and the stamp covers it) and so is
not covered by the stamp; it carries the stamp ("build") of the page it was made for, which the kit compares with the page's own
meta tag, so that a list and a page of two deployments are not mixed.

What is left out: the service worker and everything that only installs the page (sw.js, pwa_install.js, the web manifest), the
shipped games and examples (the live page opens the project's game, not the launcher's list), the admin page, the kit itself and
the files of the agent page. What is in: index.html, every script and style, the fonts, the icons, the engine, and the two files of
the live page itself (agent/live_page.js and agent/live_page.css). A script that the page gets inside of another one (tools/pwa/join_scripts.py)
is left out too: the page does not ask for it.
"""
import hashlib
import json
import os
import re
import sys

FORMAT = 'ember-agent-live'
LEFT_OUT_DIRS = ('carts/', 'examples/', 'admin/', 'agent/', 'dev/')
LEFT_OUT_FILES = {'sw.js', 'pwa_install.js', 'manifest.webmanifest', 'llms.txt', 'ember_console_page.js', 'ember_console.wasm'}   # (the program in two halves: the live page takes ember_console.js)
LIVE_PIECES = ('agent/live_page.js', 'agent/live_page.css')
OPTIONAL = {'ember_console_js.js'}   # the slower engine for a browser without WebAssembly exceptions: fetched when the page asks for it, not at the start
NAME = re.compile(r'^[A-Za-z0-9_.-]+(/[A-Za-z0-9_.-]+)*$')


def fail(message):
    print('::error::' + message)
    sys.exit(1)


def main(site):
    index = os.path.join(site, 'index.html')
    if not os.path.isfile(index):
        fail('the staged site has no index.html')
    html = open(index, encoding='utf-8').read()
    stamp = re.search(r'<meta name="ember-build" content="([0-9a-f]+)"', html)
    if not stamp:
        fail('the staged index.html has no build stamp')
    entries = {}
    inside = set()
    for name in os.listdir(site):
        if name.endswith('.js'):
            with open(os.path.join(site, name), encoding='utf-8') as f:
                held = re.match(r'/\* in this file: ([^*]*) \*/', f.readline())
            inside |= set(held.group(1).split()) - {name} if held else set()
    for dirpath, dirs, files in os.walk(site):
        dirs.sort()
        for name in sorted(files):
            path = os.path.join(dirpath, name)
            rel = os.path.relpath(path, site).replace(os.sep, '/')
            if rel in LEFT_OUT_FILES or rel in inside or rel == 'agent/live_manifest.json':
                continue
            if rel.startswith(LEFT_OUT_DIRS) and rel not in LIVE_PIECES:
                continue
            if not NAME.match(rel):
                fail('a staged file has a name the live list cannot hold: ' + rel)
            data = open(path, 'rb').read()
            entries[rel] = {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
            if rel in OPTIONAL:
                entries[rel]['optional'] = True
    for rel in LIVE_PIECES + ('index.html', 'app.js', 'ember_console.js', 'ember_console_js.js', 'console.css'):
        if rel not in entries:
            fail('the live page needs ' + rel + ' but the staged site lacks it')
    # every file the page names itself must be in the list (scripts, styles; the fonts come from fonts.css)
    for tag in re.findall(r'<(?:script|link|img)\b[^>]*>', html, re.I):
        for ref in re.findall(r'(?:src|href)\s*=\s*["\']([^"\']*)["\']', tag, re.I):
            path = ref.split('?')[0].split('#')[0]
            if not path or re.match(r'^[a-z]+:|^/|^#', ref):
                continue
            if path in LEFT_OUT_FILES:
                continue   # the live page drops these on purpose
            if path not in entries:
                fail('index.html names ' + path + ' which the live list does not hold')
    for css in [r for r in entries if r.endswith('.css')]:
        for ref in re.findall(r'url\(([^)]*)\)', open(os.path.join(site, css), encoding='utf-8').read()):
            ref = ref.strip('\'" ')
            if ref and not re.match(r'^(data:|[a-z]+:|/|#)', ref):
                target = os.path.normpath(os.path.join(os.path.dirname(css), ref.split('?')[0].split('#')[0])).replace(os.sep, '/')
                if target not in entries:
                    fail(css + ' names ' + target + ' which the live list does not hold')
    manifest = {'format': FORMAT, 'build': stamp.group(1), 'files': entries}
    with open(os.path.join(site, 'agent', 'live_manifest.json'), 'w', encoding='utf-8') as fh:
        json.dump(manifest, fh, indent=1, sort_keys=True)
        fh.write('\n')
    total = sum(e['bytes'] for e in entries.values())
    print('live page list: ' + str(len(entries)) + ' files, ' + str(total) + ' bytes, build ' + stamp.group(1), file=sys.stderr)


if __name__ == '__main__' and len(sys.argv) == 2 and os.path.isdir(sys.argv[1]):
    main(os.path.abspath(sys.argv[1]))
else:
    print('usage: stage_live_manifest.py SITE_DIR', file=sys.stderr)
    sys.exit(2)

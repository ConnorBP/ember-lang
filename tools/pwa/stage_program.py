#!/usr/bin/env python3
"""The program of a staged Ember Pocket site in two halves (called by tools/stage_console_site.sh before the content hash is taken).

  stage_program.py SITE

web/console/ember_console.js holds the whole program as base64 text inside a script: one file, which every tool and every host can use, but a third
larger over the line than the program itself, and the browser can begin to compile it only when all of it has come and been decoded. This step writes

  SITE/ember_console.wasm     the program itself, with one custom section "ember.build" at its end: 16 digits of the SHA-256 of the two together
  SITE/ember_console_page.js  ember_console.js without it; it carries the same digits (createEmberConsole.wasmBuild)
  SITE/index.html             the start script (page_start.js) in the head, before the first stylesheet and the first script that is a file

The page asks for each under the start of its own SHA-256, as for a game, and not under the stamp of the whole site: most updates of the site leave the program as it is,
and a browser that has it then fetches none of it again (it is most of what a start weighs); and the worker can tell whether what it was given is what the address says.
The page compares the digits inside before it puts the two together, so the halves of two builds are never mixed (app.js, splitProgram). ember_console.js stays
on the site: the page falls back to it, and the agent kit takes it. A page whose ember_console.js holds no program (the small sites of the staging
tests) is left as it is.
"""
import base64
import hashlib
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
OPEN, CLOSE = 'return base64Decode("', '")'
SCRIPT, WASM = 'ember_console_page.js', 'ember_console.wasm'


def fail(message):
    print('::error::' + message)
    sys.exit(1)


def uleb(n):
    out = bytearray()
    while True:
        b = n & 127
        n >>= 7
        out.append(b | (128 if n else 0))
        if not n:
            return bytes(out)


def main(site):
    for name in (SCRIPT, WASM):
        if os.path.exists(os.path.join(site, name)):
            fail('web/console/ holds ' + name + ', which the staging makes (tools/pwa/stage_program.py)')
    text = open(os.path.join(site, 'ember_console.js'), encoding='ascii').read()
    if text.count(OPEN) != 1:
        if text:
            fail('ember_console.js does not hold its program the way stage_program.py knows')
        print('no program in ember_console.js: the page stays as it is', file=sys.stderr)
        return
    a = text.index(OPEN) + len(OPEN)
    b = text.index(CLOSE, a)
    wasm = base64.b64decode(text[a:b], validate=True)
    if wasm[:8] != b'\0asm\1\0\0\0' or 'Module["instantiateWasm"]' not in text or not text.startswith('var createEmberConsole='):
        fail('the program in ember_console.js is not one the page can take in two halves')
    rest = text[:a] + text[b:].rstrip('\n') + '\n'
    build = hashlib.sha256(wasm + rest.encode('ascii')).hexdigest()[:16]
    name = b'ember.build'
    body = uleb(len(name)) + name + build.encode('ascii')
    with open(os.path.join(site, WASM), 'wb') as f:
        f.write(wasm + b'\0' + uleb(len(body)) + body)
    with open(os.path.join(site, SCRIPT), 'w', encoding='ascii') as f:
        f.write(rest + 'createEmberConsole.wasmBuild="' + build + '";\n')

    start = open(os.path.join(HERE, 'page_start.js'), encoding='utf-8').read()
    games = {}
    index = os.path.join(site, 'carts', 'index.json')
    if os.path.isfile(index):
        games = {c['id']: c['sha256'][:16] for c in json.load(open(index, encoding='utf-8'))['carts']}
    addresses = [n + '?v=' + hashlib.sha256(open(os.path.join(site, n), 'rb').read()).hexdigest()[:16] for n in (SCRIPT, WASM)]
    for old, new in (('const PROGRAM = [];', 'const PROGRAM = ' + json.dumps(addresses) + ';'), ('const GAMES = {};', 'const GAMES = ' + json.dumps(games, separators=(',', ':')) + ';')):
        if start.count(old) != 1:
            fail('page_start.js lacks the line ' + old)
        start = start.replace(old, new)
    start = re.sub(r'\A/\*.*?\*/\n', '', start, count=1, flags=re.S)
    if '</script' in start.lower() or '/*' in start[:20]:
        fail('page_start.js cannot be put into the page')
    path = os.path.join(site, 'index.html')
    html = open(path, encoding='utf-8').read()
    at = re.search(r'<link\b|<script\b[^>]*\bsrc\s*=', html, re.I)   # (it would have to wait for either of them)
    if not at or not re.search(r'<meta\s+charset\b', html[:at.start()], re.I):
        fail('index.html has no place for the start script (a stylesheet or a script after the charset)')
    html = html[:at.start()] + '<script>\n' + start + '</script>\n' + html[at.start():]
    open(path, 'w', encoding='utf-8').write(html)
    print('program ' + build + ': ' + str(len(wasm)) + ' bytes in ' + WASM, file=sys.stderr)


if __name__ == '__main__' and len(sys.argv) == 2 and os.path.isdir(sys.argv[1]):
    main(os.path.abspath(sys.argv[1]))
else:
    print('usage: stage_program.py SITE_DIR', file=sys.stderr)
    sys.exit(2)

#!/usr/bin/env python3
"""Adds the Progressive Web App parts to a staged Ember Pocket site (called by tools/stage_console_site.sh).

  stage_pwa.py before SITE   after the files are copied and before the content hash is taken: copies the manifest, the icons, the service
                             worker template and the install offer (pwa_install.js) into SITE and adds the manifest, theme colour and
                             home-screen tags, the offer and the registration script to SITE/index.html, so the hash covers all of it
  stage_pwa.py after SITE    after index.html is stamped: fills the two constants of SITE/sw.js (the version, which is the stamp, and the
                             precache list)

The page in web/console/ is never touched: only the staged copy gets these parts.
"""
import hashlib
import json
import os
import re
import shutil
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
# cached the first time they are used: the fallback module, and the program in one file when the site has it in two halves (stage_program.py)
# (the worker's own file is never cached)
UNPRECACHED = {'ember_console_js.js'}
STAMPED = ('.js', '.css')                        # the page asks for these as <name>?v=<stamp>
HEAD_TAGS = '''<link rel="manifest" href="manifest.webmanifest">
<meta name="theme-color" content="#3a4254" media="(prefers-color-scheme: light)">
<meta name="theme-color" content="#161a22" media="(prefers-color-scheme: dark)">
<meta name="mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-capable" content="yes">
<meta name="apple-mobile-web-app-title" content="Ember Pocket">
<meta name="apple-mobile-web-app-status-bar-style" content="black">
<link rel="icon" type="image/png" sizes="192x192" href="icons/icon-192.png">
<link rel="apple-touch-icon" href="icons/apple-touch-icon.png">
'''


INSTALL_TAG = '<script src="pwa_install.js"></script>\n'   # the offer to install the app; a file of its own, stamped like the others


def fail(message):
    print('::error::' + message)
    sys.exit(1)


def before(site):
    for name in ('sw.js', 'manifest.webmanifest', 'icons', 'pwa_install.js'):
        if os.path.exists(os.path.join(site, name)):
            fail('web/console/ holds ' + name + ', which the staging adds (tools/pwa/)')
    shutil.copy(os.path.join(HERE, 'manifest.webmanifest'), site)
    shutil.copy(os.path.join(HERE, 'sw_template.js'), os.path.join(site, 'sw.js'))
    shutil.copytree(os.path.join(HERE, 'icons'), os.path.join(site, 'icons'))
    shutil.copy(os.path.join(HERE, 'pwa_install.js'), site)
    register = open(os.path.join(HERE, 'pwa_register.js'), encoding='utf-8').read()
    if '</script' in register.lower():
        fail('pwa_register.js holds a closing script tag')
    path = os.path.join(site, 'index.html')
    html = open(path, encoding='utf-8').read()
    head = re.search(r'</head\s*>', html, re.I)
    body = list(re.finditer(r'</body\s*>', html, re.I))
    if not head or not body:
        fail('the staged index.html has no </head> or no </body> to add the PWA parts to')
    at = body[-1].start()
    html = html[:head.start()] + HEAD_TAGS + html[head.start():at] + INSTALL_TAG + '<script>\n' + register + '</script>\n' + html[at:]
    open(path, 'w', encoding='utf-8').write(html)


def after(site):
    html = open(os.path.join(site, 'index.html'), encoding='utf-8').read()
    stamps = re.findall(r'<meta\s+name="ember-build"\s+content="([0-9a-f]+)"', html)
    if len(stamps) != 1:
        fail('the staged index.html needs exactly one ember-build stamp before the service worker is generated')
    stamp = stamps[0]
    program = re.search(r'wasmBuild="([0-9a-f]{16})"', open(os.path.join(site, 'ember_console_page.js'), encoding='utf-8').read()).group(1) if os.path.isfile(os.path.join(site, 'ember_console.wasm')) else ''
    unprecached = UNPRECACHED | ({'ember_console.js'} if os.path.isfile(os.path.join(site, 'ember_console.wasm')) else set())
    entries, size, runtime = [], 0, {}
    for dirpath, dirs, files in os.walk(site):
        dirs.sort()
        for name in sorted(files):
            rel = os.path.relpath(os.path.join(dirpath, name), site).replace(os.sep, '/')
            bytes_ = os.path.getsize(os.path.join(dirpath, name))
            if rel == 'sw.js':
                continue
            if rel.startswith('agent/'):   # the agent kit (its own file, the manifest, the skills) is for people's coding agents, not for every player: never precached
                continue
            if rel in unprecached:
                runtime[rel] = bytes_
                continue
            size += bytes_
            if rel.startswith(('carts/', 'examples/')) and rel.endswith('.ember'):   # (the editor's examples are asked for the same way, examples/ID.ember?v=...)
                # the page asks for a game as carts/NAME.ember?v=<start of its SHA-256> (web/console/cart_fetch.js): the worker keeps it under that address,
                # and checks the bytes against it when it installs. carts/index.json is plain.
                digest = hashlib.sha256(open(os.path.join(dirpath, name), 'rb').read()).hexdigest()
                entries.append(rel + '?v=' + digest[:16])
                continue
            if program and rel in ('ember_console.wasm', 'ember_console_page.js'):   # (under digits of their own: stage_program.py)
                entries.append(rel + '?v=' + program)
                continue
            entries.append('./' if rel == 'index.html' else rel + '?v=' + stamp if rel.endswith(STAMPED) else rel)
    entries.sort(key=lambda e: (e != './', e))
    path = os.path.join(site, 'sw.js')
    worker = open(path, encoding='utf-8').read()
    for old, new in (("const VERSION = 'unstamped';", "const VERSION = '" + stamp + "';"),
                     ('const PRECACHE = [];', 'const PRECACHE = ' + json.dumps(entries, indent=2) + ';')):
        if worker.count(old) != 1:
            fail('sw_template.js lacks the line ' + old)
        worker = worker.replace(old, new)
    open(path, 'w', encoding='utf-8').write(worker)
    print('service worker ' + stamp + ': precaches ' + str(len(entries)) + ' files, ' + str(size) + ' bytes; cached on first use: ' +
          ', '.join(k + ' ' + str(v) + ' bytes' for k, v in sorted(runtime.items())), file=sys.stderr)


if __name__ == '__main__' and len(sys.argv) == 3 and sys.argv[1] in ('before', 'after') and os.path.isdir(sys.argv[2]):
    (before if sys.argv[1] == 'before' else after)(os.path.abspath(sys.argv[2]))
else:
    print('usage: stage_pwa.py before|after SITE_DIR', file=sys.stderr)
    sys.exit(2)

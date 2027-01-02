#!/usr/bin/env python3
"""Adds the Progressive Web App parts to a staged Ember Pocket site (called by tools/stage_console_site.sh).

  stage_pwa.py before SITE   after the files are copied and before the content hash is taken: copies the manifest, the icons, the service
                             worker template and the install offer (pwa_install.js) into SITE and adds the manifest, theme colour and
                             home-screen tags and the registration script, which also loads the offer, to SITE/index.html, so the hash covers all of it
  stage_pwa.py after SITE    after index.html is stamped: fills the two constants of SITE/sw.js (the version, which is the stamp, and the
                             precache list)
  stage_pwa.py check SITE    last, also of the site as it is published: it has a sw.js, of the page's build

Whether the site has the worker says the file worker_mode beside this one (on or off), or EMBER_WORKER in the environment. With off SITE/sw.js is sw_off.js, which clears
the store and takes itself out of the browser, and the page registers no worker. That is the way to take it back: a site without sw.js leaves every visitor with the worker they have.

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
# not in the worker's list at all: the agent kit (its own file, the manifest, the skills) is for people's coding agents, and for admin/ the worker never answers
APART = ('agent/', 'admin/')
WORKERS = {'on': 'sw_template.js', 'off': 'sw_off.js'}
STAMPED = ('.js', '.css', 'carts/index.json', 'examples/index.json')                        # the page asks for these as <name>?v=<stamp> (endings)
HOSTS_OWN = {'_headers', '_redirects', '_routes.json', '_worker.js'}                         # read by the host, served to nobody (tools/pwa/pages_host.cjs has the rules of that host)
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



def fail(message):
    print('::error::' + message)
    sys.exit(1)


def inside(site):
    """the scripts that the page gets inside of another one (join_scripts.py): nobody asks for them by name but the agent kit"""
    names = set()
    for name in os.listdir(site):
        if name.endswith('.js'):
            with open(os.path.join(site, name), encoding='utf-8') as f:
                held = re.match(r'/\* in this file: ([^*]*) \*/', f.readline())
            names |= set(held.group(1).split()) - {name} if held else set()
    return names


def which_worker():
    which, where = os.environ.get('EMBER_WORKER'), 'EMBER_WORKER'
    if not which:
        where = 'tools/pwa/worker_mode'
        with open(os.path.join(HERE, 'worker_mode'), encoding='utf-8') as f:
            which = ' '.join(line.strip() for line in f if line.strip() and not line.startswith('#'))
    if which not in WORKERS:
        fail(where + ' says "' + which + '": on or off')
    return which


def before(site):
    for name in ('sw.js', 'manifest.webmanifest', 'icons', 'pwa_install.js'):
        if os.path.exists(os.path.join(site, name)):
            fail('web/console/ holds ' + name + ', which the staging adds (tools/pwa/)')
    shutil.copy(os.path.join(HERE, 'manifest.webmanifest'), site)
    shutil.copy(os.path.join(HERE, WORKERS[which_worker()]), os.path.join(site, 'sw.js'))
    shutil.copytree(os.path.join(HERE, 'icons'), os.path.join(site, 'icons'))
    shutil.copy(os.path.join(HERE, 'pwa_install.js'), site)
    register = open(os.path.join(HERE, 'pwa_register.js'), encoding='utf-8').read()
    if register.count("const WORKER = 'on';") != 1:
        fail('pwa_register.js lacks its line for the worker')
    register = register.replace("const WORKER = 'on';", "const WORKER = '" + which_worker() + "';")
    if '</script' in register.lower():
        fail('pwa_register.js holds a closing script tag')
    path = os.path.join(site, 'index.html')
    html = open(path, encoding='utf-8').read()
    head = re.search(r'</head\s*>', html, re.I)
    body = list(re.finditer(r'</body\s*>', html, re.I))
    if not head or not body:
        fail('the staged index.html has no </head> or no </body> to add the PWA parts to')
    at = body[-1].start()
    html = html[:head.start()] + HEAD_TAGS + html[head.start():at] + '<script>\n' + register + '</script>\n' + html[at:]
    open(path, 'w', encoding='utf-8').write(html)


def after(site):
    html = open(os.path.join(site, 'index.html'), encoding='utf-8').read()
    stamps = re.findall(r'<meta\s+name="ember-build"\s+content="([0-9a-f]+)"', html)
    if len(stamps) != 1:
        fail('the staged index.html needs exactly one ember-build stamp before the service worker is generated')
    stamp = stamps[0]
    unprecached = UNPRECACHED | ({'ember_console.js'} if os.path.isfile(os.path.join(site, 'ember_console.wasm')) else set())
    entries, size, runtime, sums, held = [], 0, {}, {}, inside(site)
    for dirpath, dirs, files in os.walk(site):
        dirs.sort()
        for name in sorted(files):
            rel = os.path.relpath(os.path.join(dirpath, name), site).replace(os.sep, '/')
            bytes_ = os.path.getsize(os.path.join(dirpath, name))
            if rel == 'sw.js':
                continue
            if rel.startswith(APART):
                continue
            if rel in held:
                continue
            if rel != 'index.html' and rel.endswith('.html') or rel in HOSTS_OWN:
                # One such file in the list, and no visitor ever gets the worker: it takes only files that come as they are, all or none. (So it was from 2026-12-15 to 2027-01-02, with admin/index.html.)
                fail(rel + ' would be in the worker\'s list, and the public host ' + ('serves no file of that name' if rel in HOSTS_OWN else 'answers that address with a redirect (308)') +
                     ': no visitor would get the worker. Put its folder into APART (tools/pwa/stage_pwa.py), or add it to the site after the staging (tools/build_pages_site.sh)')
            if rel.endswith(STAMPED) and rel != 'ember_console_page.js':
                # asked for under the stamp of the site, which says nothing about the content: the worker gets the digits of each to compare. Never the page itself: the host may add
                # something to it (the public one does); it says its stamp in its text.
                sums[rel] = hashlib.sha256(open(os.path.join(dirpath, name), 'rb').read()).hexdigest()[:16]
            if rel in unprecached:
                runtime[rel] = bytes_
                continue
            size += bytes_
            if (rel.startswith(('carts/', 'examples/')) and rel.endswith('.ember')) or rel in ('ember_console.wasm', 'ember_console_page.js'):
                # the page asks for a game or an example as carts/NAME.ember?v=<start of its SHA-256> (web/console/cart_fetch.js), and for the two halves of the program in the
                # same way (stage_program.py): the worker keeps them under that address, and checks the bytes against it
                digest = hashlib.sha256(open(os.path.join(dirpath, name), 'rb').read()).hexdigest()
                entries.append(rel + '?v=' + digest[:16])
                continue
            entries.append('./' if rel == 'index.html' else rel + '?v=' + stamp if rel.endswith(STAMPED) else rel)
    entries.sort(key=lambda e: (e != './', e))
    if which_worker() == 'off':   # (the list is made all the same: what would stop the worker is found before it is turned on)
        path = os.path.join(site, 'sw.js')
        text = open(path, encoding='utf-8').read()
        if text.count("const VERSION = 'unstamped';") != 1:
            fail('sw_off.js lacks its line for the version')
        open(path, 'w', encoding='utf-8').write(text.replace("const VERSION = 'unstamped';", "const VERSION = '" + stamp + "';"))
        print('service worker ' + stamp + ': OFF, it clears its store and takes itself out of every browser that has it', file=sys.stderr)
        return
    path = os.path.join(site, 'sw.js')
    worker = open(path, encoding='utf-8').read()
    for old, new in (("const VERSION = 'unstamped';", "const VERSION = '" + stamp + "';"),
                     ('const PRECACHE = [];', 'const PRECACHE = ' + json.dumps(entries, indent=2) + ';'),
                     ('const SUMS = {};', 'const SUMS = ' + json.dumps(sums, sort_keys=True, indent=1) + ';')):
        if worker.count(old) != 1:
            fail('sw_template.js lacks the line ' + old)
        worker = worker.replace(old, new)
    open(path, 'w', encoding='utf-8').write(worker)
    print('service worker ' + stamp + ': precaches ' + str(len(entries)) + ' files, ' + str(size) + ' bytes; cached on first use: ' +
          ', '.join(k + ' ' + str(v) + ' bytes' for k, v in sorted(runtime.items())), file=sys.stderr)


def check(site):
    # Once a visitor's browser has the worker, only another worker takes it away. A site without sw.js leaves it in charge for good, whatever is wrong with it: seen on 2027-01-02 with one
    # that answered the page with an error.
    path = os.path.join(site, 'sw.js')
    if not os.path.isfile(path):
        fail('the site has no sw.js, and whoever has the offline worker would keep the one they have for good. To take it back, write off into tools/pwa/worker_mode: that publishes one that clears its store and takes itself out')
    version = re.findall(r"^const VERSION = '([^']*)';$", open(path, encoding='utf-8').read(), re.M)
    stamps = re.findall(r'<meta\s+name="ember-build"\s+content="([0-9a-f]+)"', open(os.path.join(site, 'index.html'), encoding='utf-8').read())
    if not stamps or version != stamps:
        fail('sw.js is of build ' + (' '.join(version) or 'none') + ' and the page of ' + (' '.join(stamps) or 'none'))


STEPS = {'before': before, 'after': after, 'check': check}
if __name__ == '__main__' and len(sys.argv) == 3 and sys.argv[1] in STEPS and os.path.isdir(sys.argv[2]):
    STEPS[sys.argv[1]](os.path.abspath(sys.argv[2]))
else:
    print('usage: stage_pwa.py before|after|check SITE_DIR', file=sys.stderr)
    sys.exit(2)

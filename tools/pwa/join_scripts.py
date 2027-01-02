#!/usr/bin/env python3
"""The page's scripts of a staged site in as few files as possible (called by tools/stage_console_site.sh after the comments are gone and before the content hash is taken).

  join_scripts.py SITE

Script tags of SITE/index.html that stand directly one after the other become one tag: the file of the last one (app.js, page_sign.js) then holds them all, in their order, and
the page names only that one. In web/console/ nothing changes, and every file stays on the site under its own name too: the agent kit fetches some of them.

Why: a browser that has kept a page's scripts in their compiled form reads each one on a thread of its pool, and in Chromium on Linux such a thread can wait for the page while the
page, in the middle of a layout, waits for a font that needs a thread of the same pool. With 46 scripts every thread was taken, and now and then the page stood still for good
(docs/planning/plan_WEB_RUNTIME.md, "One file for the page"). The smallest pool has three threads: as few script files as possible should be on their way while the page has a body to lay
out (today one, app.js: the script around the program comes as text, page_start.js). That makes it rare, it is no promise: other work of the browser's script engine can hold a thread in the same way.
page_sign.js has run before there is a body, and the offer to install the app comes after the page is loaded.

Joining is only right for files that are closed in themselves, and this step does not hope for it: every file must be one function that is called at once and has its strict mode
inside, or one value for window.NAME, and must not ask for its own tag. Anything else stops the staging with the name of the file. A file that throws does not take the ones after it
with it, as it did not before: each stands in a try of its own, and what it threw is thrown again a moment later, for the browser's console.

The first line of a joined file says what it holds ("/* in this file: a.js b.js */"); stage_pwa.py and stage_live_manifest.py read it, so that nobody fetches those twice.
"""
import importlib.util
import json
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
TAG = r'<script src="([A-Za-z0-9_-]+\.js)"></script>'
RUN = re.compile(TAG + r'(?:\s*' + TAG + r')+')
CALLED_AT_ONCE = re.compile(r"\(function \([A-Za-z0-9_$, ]*\) \{\s*'use strict';")
sys.dont_write_bytecode = True   # (no __pycache__ beside the sources)
spec = importlib.util.spec_from_file_location('thin_scripts', os.path.join(HERE, 'thin_scripts.py'))
thin = importlib.util.module_from_spec(spec)
spec.loader.exec_module(thin)


def fail(message):
    print('::error::' + message)
    sys.exit(1)


def outside(s):
    """What stands outside of every bracket: words and signs as they are, a bracket with all it holds as (begin, end)."""
    out, open_, i, n, last, begin = [], [], 0, len(s), '', 0
    while i < n:
        c, j = s[i], i + 1
        if c.isspace():
            i = j
            continue
        if s.startswith(('//', '/*'), i):
            raise thin.Unsure('a comment')   # (thin_scripts.py took them out, or was not sure about this file)
        if c in '"\'':
            j = thin.text_end(s, i, n)
        elif c == '`':
            j = template_end(s, i + 1, n)
        elif c == '/' and last == '}':
            raise thin.Unsure('a "/" after a "}"')
        elif c == '/' and not (last and (last[-1] in ')]"\'`' or (thin.WORD.match(last[-1]) and last not in thin.BEFORE_EXPRESSION))):   # (an expression, not a division)
            j = thin.expression_end(s, i, n)
        elif thin.WORD.match(c):
            while j < n and thin.WORD.match(s[j]):
                j += 1
        last = ')' if c == '/' and j > i + 1 else s[i:j]
        if c in '([{':
            if not open_:
                begin = i
            open_.append({'(': ')', '[': ']', '{': '}'}[c])
        elif c in ')]}':
            if not open_ or open_.pop() != c:
                raise thin.Unsure('a "' + c + '" that closes nothing')
            if not open_:
                out.append((begin, j))
        elif not open_:
            out.append(s[i:j])
        i = j
    if open_:
        raise thin.Unsure('a bracket that is not closed')
    return out


def template_end(s, i, n):   # the place after the ` that ends the template whose text begins at i
    while i < n:
        if s[i] == '\\':
            i += 2
        elif s[i] == '`':
            return i + 1
        elif s.startswith('${', i):
            depth, i = 1, i + 2
            while i < n and depth:
                if s[i] in '"\'':
                    i = thin.text_end(s, i, n)
                    continue
                if s[i] == '`':
                    i = template_end(s, i + 1, n)
                    continue
                depth += (s[i] == '{') - (s[i] == '}')
                i += 1
        else:
            i += 1
    raise thin.Unsure('a template without an end')


def closed(s):
    """'' when the file is closed in itself, else what is wrong with it"""
    try:
        o = outside(s)
    except thin.Unsure as e:
        return 'it could not be read: ' + str(e)
    if re.search(r'\bcurrentScript\b', s):
        return 'it asks for its own tag (currentScript)'
    if len(o) == 3 and isinstance(o[0], tuple) and isinstance(o[1], tuple) and s[o[1][0]] == '(' and o[2] == ';':
        return '' if CALLED_AT_ONCE.match(s, o[0][0]) else 'its function does not begin with \'use strict\''
    if len(o) == 6 and o[:2] == ['window', '.'] and o[3] == '=' and isinstance(o[4], tuple) and o[5] == ';':
        try:
            json.loads(s[o[4][0]:o[4][1]])
            return ''
        except ValueError:
            return 'its value is not plain data'
    return 'it is not one function that is called at once, nor one value for window.NAME'


def main(site):
    path = os.path.join(site, 'index.html')
    html = open(path, encoding='utf-8').read()
    said = []

    def join(run):
        names = re.findall(TAG, run.group(0))
        if len(set(names)) != len(names):
            fail('index.html names a script twice: ' + ', '.join(sorted(n for n in set(names) if names.count(n) > 1)))
        parts = []
        for name in names:
            file = os.path.join(site, name)
            if not os.path.isfile(file):
                return run.group(0)   # (the staging says at its end that it is missing)
            text = open(file, encoding='utf-8').read()
            wrong = text and closed(text)
            if wrong:
                fail(name + ' cannot stand in one file with the page\'s other scripts: ' + wrong)
            parts.append('/* ' + name + ' */\ntry {\n' + text.rstrip('\n') + '\n} catch (e) { setTimeout(function () { throw e; }, 0); }\n')
        with open(os.path.join(site, names[-1]), 'w', encoding='utf-8') as f:
            f.write('/* in this file: ' + ' '.join(names) + ' */\n' + ''.join(parts))
        said.append(names[-1] + ' holds ' + str(len(names)) + ' scripts')
        return '<script src="' + names[-1] + '"></script>'

    html = re.sub(r'<!--.*?-->|' + RUN.pattern, lambda m: m.group(0) if m.group(0).startswith('<!--') else join(m), html, flags=re.S)
    open(path, 'w', encoding='utf-8').write(html)
    print('joined: ' + ('; '.join(said) or 'nothing, no two scripts stand together'), file=sys.stderr)


if __name__ == '__main__' and len(sys.argv) == 2 and os.path.isdir(sys.argv[1]):
    main(os.path.abspath(sys.argv[1]))
else:
    print('usage: join_scripts.py SITE_DIR', file=sys.stderr)
    sys.exit(2)

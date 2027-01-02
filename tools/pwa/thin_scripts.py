#!/usr/bin/env python3
"""The page's scripts and styles of a staged site without their comments and indentation (called by tools/stage_console_site.sh before any length or hash of them is taken).

  thin_scripts.py SITE [F..]  thins SITE/*.js and SITE/*.css in place (or only the files named), and says what it saved
  thin_scripts.py --print F   prints one file thinned (the tests use it)

A third of what the page's scripts weigh over the line is for the people who read them in the repository. Nothing else is changed: every name, every line of code and
every line break between two statements stays, so an error in a browser's console still names a line one can find. Strings, templates and regular expressions are
copied as they are. A file this reader is not sure about (a "/" that may be either a division or an expression, a text without an end) stays as it is, and the test
(console/tests/thin_scripts_test.cjs) says so: it also compares the syntax tree of every file with that of its source.

Left alone: the generated modules (ember_console*.js), the worker, and everything in a folder (the agent kit's files have hashes of their own).
"""
import os
import re
import sys

WORD = re.compile(r'[A-Za-z0-9_$]')
BEFORE_EXPRESSION = {'return', 'typeof', 'case', 'in', 'of', 'delete', 'void', 'throw', 'new', 'instanceof', 'else', 'do', 'yield', 'await'}


class Unsure(Exception):
    pass


def text_end(s, i, n):   # the place after the quoted text that begins at i
    q = s[i]
    i += 1
    while i < n:
        c = s[i]
        if c == '\\':
            i += 2
            continue
        if c == q:
            return i + 1
        if c == '\n':
            raise Unsure('a text without an end')
        i += 1
    raise Unsure('a text without an end')


def expression_end(s, i, n):   # the place after the regular expression that begins at i, without its flags
    i += 1
    inside = False
    while i < n:
        c = s[i]
        if c == '\\':
            i += 2
            continue
        if c == '\n':
            break
        if c == '[':
            inside = True
        elif c == ']':
            inside = False
        elif c == '/' and not inside:
            return i + 1
        i += 1
    raise Unsure('a regular expression without an end')


def thin_js(s):
    """(kept pieces of code with whether their line breaks and spaces are their own), joined"""
    out = []            # finished text
    n, i = len(s), 0
    fresh = True        # at the start of an output line: spaces here are indentation
    last = ''           # the last character of code
    word = ''           # the word that ends there, if it is one
    gap = False         # a space is owed before the next code on this line
    depth = []          # open templates: the number of braces open inside each ${ }

    def put(t):
        nonlocal fresh, gap, last, word
        if gap and not fresh:
            out.append(' ')
        gap = False
        out.append(t)
        fresh = False
        m = re.search(r'[A-Za-z0-9_$]+\Z', t)
        if m and m.group(0) == t and last and WORD.match(last) and out[-2:-1] != [' ']:
            word += t
        else:
            word = m.group(0) if m else ''
        last = t[-1]

    def newline():
        nonlocal fresh, gap
        gap = False
        if not fresh:
            out.append('\n')
            fresh = True

    def template(i):   # from after a ` or the } of a ${ }: to the next ${ or the end
        a = i
        while i < n:
            c = s[i]
            if c == '\\':
                i += 2
                continue
            if c == '`':
                return s[a:i + 1], i + 1, False
            if c == '$' and s[i + 1:i + 2] == '{':
                return s[a:i + 2], i + 2, True
            i += 1
        raise Unsure('a template without an end')

    while i < n:
        c = s[i]
        if c == '\n':
            newline()
            i += 1
        elif c in ' \t\r':
            gap = True
            i += 1
        elif c == '/' and s[i + 1:i + 2] == '/':
            j = s.find('\n', i)
            i = n if j < 0 else j
        elif c == '/' and s[i + 1:i + 2] == '*':
            j = s.find('*/', i + 2)
            if j < 0:
                raise Unsure('a comment without an end')
            if '\n' in s[i:j]:
                newline()
            else:
                gap = True
            i = j + 2
        elif c in '"\'':
            j = text_end(s, i, n)
            put(s[i:j])
            i = j
        elif c == '`':
            t, i, more = template(i + 1)
            put('`' + t)
            if more:
                depth.append(0)
        elif c == '/':
            if last == '}':
                raise Unsure('a "/" after a "}"')
            division = bool(last) and (last in ')]"\'`' or (WORD.match(last) is not None and word not in BEFORE_EXPRESSION))
            if last in '+-' and ''.join(out[-3:]).replace(' ', '')[-2:] in ('++', '--'):
                raise Unsure('a "/" after ++ or --')
            if division:
                put('/')
                i += 1
            else:
                j = expression_end(s, i, n)
                put(s[i:j])
                last = ')'   # a value ends here: a "/" after it divides
                word = ''
                i = j
        elif depth and c in '{}':
            if c == '}' and depth[-1] == 0:
                depth.pop()
                t, i, more = template(i + 1)
                put('}' + t)
                if more:
                    depth.append(0)
            else:
                depth[-1] += 1 if c == '{' else -1
                put(c)
                i += 1
        elif WORD.match(c):
            j = i + 1
            while j < n and WORD.match(s[j]):
                j += 1
            put(s[i:j])
            i = j
        else:
            put(c)
            i += 1
    if depth:
        raise Unsure('a template without an end')
    newline()
    return ''.join(out)


def thin_css(s):
    out, i, n = [], 0, len(s)
    while i < n:
        c = s[i]
        if c == '/' and s[i + 1:i + 2] == '*':
            j = s.find('*/', i + 2)
            if j < 0:
                raise Unsure('a comment without an end')
            out.append(' ')
            i = j + 2
        elif c in '"\'':
            j = text_end(s, i, n)
            out.append(s[i:j])
            i = j
        elif s[i:i + 4].lower() == 'url(':
            j = s.find(')', i)
            if j < 0:
                raise Unsure('an address without an end')
            out.append(s[i:j + 1])
            i = j + 1
        else:
            out.append(c)
            i += 1
    return '\n'.join(x for x in (line.strip() for line in ''.join(out).split('\n')) if x) + '\n'


def thin(name, text):
    return thin_css(text) if name.endswith('.css') else thin_js(text)


def main(site, only):
    before = after = 0
    for name in only or sorted(os.listdir(site)):
        path = os.path.join(site, name)
        if not os.path.isfile(path) or not name.endswith(('.js', '.css')) or name.startswith('ember_console') or name == 'sw.js':
            continue
        text = open(path, encoding='utf-8').read()
        try:
            small = thin(name, text)
        except Unsure as e:
            print('::warning::' + name + ' keeps its comments: ' + str(e))
            small = text
        before += len(text)
        after += len(small)
        open(path, 'w', encoding='utf-8').write(small)
    print('scripts and styles: ' + str(before) + ' bytes, without comments and indentation ' + str(after), file=sys.stderr)


if __name__ == '__main__':
    if len(sys.argv) == 3 and sys.argv[1] == '--print':
        sys.stdout.write(thin(sys.argv[2], open(sys.argv[2], encoding='utf-8').read()))
    elif len(sys.argv) >= 2 and os.path.isdir(sys.argv[1]):
        main(os.path.abspath(sys.argv[1]), sys.argv[2:])
    else:
        print('usage: thin_scripts.py SITE_DIR [FILE...] | --print FILE', file=sys.stderr)
        sys.exit(2)

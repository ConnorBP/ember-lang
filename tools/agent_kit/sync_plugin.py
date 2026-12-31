#!/usr/bin/env python3
"""Keeps plugins/ember-pocket/ in step with its sources (one source for each file).

  sync_plugin.py [--check] [REPO_ROOT]

The plugin carries copies of web/console/agent/ember-kit.mjs and of every skill under ai-skills/ (a plugin is installed on its own, it cannot
reach into the rest of the repository). Without --check the copies are written; with it the exit code is 1 when any copy is stale or missing,
or when the plugin holds a file that no source explains.
"""
import os
import shutil
import sys


def wanted(root):
    out = {'ember-kit.mjs': os.path.join(root, 'web', 'console', 'agent', 'ember-kit.mjs')}
    skills = os.path.join(root, 'ai-skills')
    for name in sorted(os.listdir(skills)):
        base = os.path.join(skills, name)
        if not os.path.isfile(os.path.join(base, 'SKILL.md')):
            continue
        for dirpath, dirs, files in os.walk(base):
            dirs.sort()
            for f in sorted(files):
                p = os.path.join(dirpath, f)
                out['skills/' + name + '/' + os.path.relpath(p, base).replace(os.sep, '/')] = p
    return out


def main():
    args = [a for a in sys.argv[1:] if a != '--check']
    check = '--check' in sys.argv[1:]
    root = os.path.abspath(args[0]) if args else os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
    plugin = os.path.join(root, 'plugins', 'ember-pocket')
    bad = []
    want = wanted(root)
    for rel, src in want.items():
        dst = os.path.join(plugin, *rel.split('/'))
        same = os.path.isfile(dst) and open(dst, 'rb').read() == open(src, 'rb').read()
        if same:
            continue
        bad.append(rel)
        if not check:
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copyfile(src, dst)
    # nothing in the generated places without a source
    for top in ('skills',):
        for dirpath, dirs, files in os.walk(os.path.join(plugin, top)):
            for f in files:
                rel = os.path.relpath(os.path.join(dirpath, f), plugin).replace(os.sep, '/')
                if rel not in want:
                    bad.append(rel + ' (no source)')
    if check and bad:
        print('::error::plugins/ember-pocket is out of step with its sources: ' + ', '.join(bad) + ' (run python3 tools/agent_kit/sync_plugin.py)')
        sys.exit(1)
    print(('plugin in step' if check else 'plugin synced') + ', ' + str(len(want)) + ' files' + ('' if check or not bad else ', ' + str(len(bad)) + ' written'))


main()

#!/usr/bin/env python3
"""Adds the agent kit's files to a staged Ember Pocket site (called by tools/stage_console_site.sh, before the content hash).

  stage_agent_kit.py REPO_ROOT SITE_DIR

It copies every skill under REPO_ROOT/ai-skills/<name>/ (a folder with a SKILL.md) to SITE/agent/skills/<name>/, then writes
SITE/agent/manifest.json: the files the kit may use, each with its length and SHA-256 (the kit checks every download against
it and uses nothing that does not match). The manifest holds no stamp of its own (the stamp is the hash of the whole site,
manifest included); the kit's cache is by content.
"""
import hashlib
import json
import os
import re
import shutil
import sys

# what the kit reads from the page's own files (it runs them, so the bundler, the share links, the hints and the cost figures
# are the page's, not a copy), and the two engines
PAGE_FILES = ['ember_console.js', 'ember_console_js.js', 'cart_bundle.js', 'cart_share.js', 'ide_lex.js', 'editor.js', 'ide_docs_data.js', 'saves.js', 'world_file.js', 'music_kit.js', 'music_find.js', 'board_words.js']
KIT = 'agent/ember-kit.mjs'
FORMAT = 'ember-agent-kit'


def fail(message):
    print('::error::' + message)
    sys.exit(1)


def main(root, site):
    skills_src = os.path.join(root, 'ai-skills')
    skills_dst = os.path.join(site, 'agent', 'skills')
    names = sorted(n for n in os.listdir(skills_src) if os.path.isfile(os.path.join(skills_src, n, 'SKILL.md')))
    if not names:
        fail('ai-skills/ holds no skill')
    for name in names:
        shutil.copytree(os.path.join(skills_src, name), os.path.join(skills_dst, name), dirs_exist_ok=False)
    kit_path = os.path.join(site, KIT)
    if not os.path.isfile(kit_path):
        fail('web/console/agent/ember-kit.mjs is missing')
    kit_version = re.search(r"KIT_VERSION = '([0-9.]+)'", open(kit_path, encoding='utf-8').read())
    if not kit_version:
        fail('ember-kit.mjs has no KIT_VERSION')
    rels = [KIT] + PAGE_FILES
    for dirpath, dirs, files in os.walk(skills_dst):
        dirs.sort()
        for f in sorted(files):
            rels.append(os.path.relpath(os.path.join(dirpath, f), site).replace(os.sep, '/'))
    entries = {}
    for rel in rels:
        p = os.path.join(site, rel)
        if not os.path.isfile(p):
            fail('the kit needs ' + rel + ' but the staged site lacks it')
        data = open(p, 'rb').read()
        entries[rel] = {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}
    manifest = {'format': FORMAT, 'kit': kit_version.group(1), 'skills': names, 'files': entries}
    with open(os.path.join(site, 'agent', 'manifest.json'), 'w', encoding='utf-8') as fh:
        json.dump(manifest, fh, indent=1, sort_keys=True)
        fh.write('\n')
    print('agent kit ' + kit_version.group(1) + ': ' + str(len(entries)) + ' files in the manifest, skills: ' + ', '.join(names), file=sys.stderr)


if __name__ == '__main__' and len(sys.argv) == 3 and os.path.isdir(sys.argv[1]) and os.path.isdir(sys.argv[2]):
    main(os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]))
else:
    print('usage: stage_agent_kit.py REPO_ROOT SITE_DIR', file=sys.stderr)
    sys.exit(2)

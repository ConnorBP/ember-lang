# ember — AI skills

Prompt-time skill files for AI coding assistants. Each subfolder is a
self-contained skill with a `SKILL.md` (YAML frontmatter + markdown body) that
teaches an assistant how to work with ember at the current version.

## Available skills

| Skill | Description |
|---|---|
| [`ember-language`](./ember-language/SKILL.md) | Write and debug `.ember` scripts: type system, containers, syntax, 5 backends, 30 IR pass names, CLI, VST3, extensions, safety model |
| [`ember-game-maker`](./ember-game-maker/SKILL.md) | The way of working for a coding agent that makes a game for the Ember Pocket with the agent kit (`web/console/agent/ember-kit.mjs`): write, check, play and look at the pictures, test, soak, link; what makes a good game; the compiler messages you will meet |
| [`ember-console`](./ember-console/SKILL.md) | Build games for the Ember Pocket (`EP-16`) & Plus (`EP-16+`) retro console: 160 natives, sprites/depth/palettes, `@shader` GLSL ES 3.00 GPU shaders, `vox_*` voxel/block worlds, dynamic audio & S3–S5 music mix, saves, leaderboards, cart bundling & testing |
| [`ember-music`](./ember-music/SKILL.md) | Good music and sound for an Ember Pocket game: the tune text, how a good tune is built (mood to key and mode, bass, phrase and answer, drums, sections), tunes to copy (`tunes/`), cues, sound effects |
| [`ember-look`](./ember-look/SKILL.md) | The look of an Ember Pocket game: five ready looks to take (`looks/`: night sky with light, sunset city, water, heat and embers, mist) with a picture each, shaders and light, what makes a 160 x 144 picture read well |

## Installing

The five skills are also served by the website (`/agent/skills/`) and written into a project by `node ember-kit.mjs init`; `plugins/ember-pocket/` carries copies for the Claude Code plugin (`python3 tools/agent_kit/sync_plugin.py` keeps them in step).

Copy a skill folder into your assistant's skills directory (for example, `~/.pi/skills/`):

```bash
# Linux / macOS / Git Bash
cp -r ai-skills/ember-language ~/.pi/skills/
cp -r ai-skills/ember-console ~/.pi/skills/
```

Assistants discover each skill from its `SKILL.md` YAML frontmatter (`name` + `description`). Any assistant that supports markdown instruction files can also consume either `SKILL.md` directly — point it at the file or include it in system instructions.

For repository-level build, test, web-module, and PR conventions, see [`AGENTS.md`](../AGENTS.md) at the repo root.

## Updating

Keep these skills in sync with the implementation:
- Language/compiler changes → update [`ember-language/SKILL.md`](./ember-language/SKILL.md).
- Console native, shader, voxel, music, or cart-packaging changes → update [`ember-console/SKILL.md`](./ember-console/SKILL.md).

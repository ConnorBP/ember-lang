# Ember Lang Active Work Queue

Unchecked items (`- [ ]`) are tracked automatically by the workspace `Stop` hook
([.agents/hooks.json](.agents/hooks.json)) and the daily 5:00 AM scheduled run.
Check off finished items (`- [x]`) as work lands. To temporarily pause automatic
`Stop`-hook continuation while keeping open TODOs, create `.agents/PAUSE_TODOS`.

- [ ] **Ember Pocket Dynamic Audio & Procedural Music** (`docs/ROADMAP.md#L1333-L1364`): add game-state-driven runtime music control natives (per-lane mute/gain for `lead`/`bass`/`arp`/`drums`, tempo/intensity scaling, runtime `vary` toggles/modes/seeds, bar-quantized stingers for stormy areas), flexible multi-section and per-lane piano-roll swapping on bar boundaries, and live `key` transposition, `mode` remapping, and generator re-targeting (`mood`/`seed`/`rolls`/`tps`/timbre) onto existing piano rolls in `console/core/console_music.inc`, `web/console/music_kit.js`, and `web/console/ide_music.js`.
- [ ] **Last Ember ("Ember Run") Rare Power-Ups** (`docs/ROADMAP.md#L1368-L1398`): add rare Slow Motion ("Time Ember") collectible (~4-6s scaled world scroll & hazard motion with crisp jump/flare control, HUD countdown, smooth ramp-back, and optional `tps` tempo dip), plus Ash Shield, Flare Surge, Kindling Magnet/Overdrive (`2X`), and Solar Pulse gated cleanly for `< 20,000` golden parity (`last_ember_storm_test.cjs`, `storm_model.cjs`), plus an optional Slow-Motion Hourglass relic in `console/carts/cinder_run/`.

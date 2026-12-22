# plan_MUSIC_PLUGIN: Hearthbox, Ember Pocket's music system as a VST3 instrument

**Status:** plan, 2026-12-22. Branch `feat/music-plugin`, from `feat/filter-plugin` 7566bd8f. Nothing here is shipped code; the
probes of section 1 were built and run.

**The request (2026-12-22, verbatim):** "I also want to bundle our music generation system into a VST plugin." Agreed: its own plugin,
a sibling of Cinderbox (the filter plugin, `plan_FILTER_PLUGIN.md`, called **FP** here) with the same look and code side, in the same
download. Hosts: Cakewalk/Sonar, Cubase, FL Studio. Systems: Windows x64 and macOS. "The player" is the person using it.

**Promised:** it follows the project's tempo and starts and stops with it; pick a mood, a key and a seed, reroll, lock the parts to
keep; long loops do not repeat (`vary`); the notes go into the project as MIDI; a filter for each part; the tune text is there to edit,
slides included; the same configurable safety limiter.

**Rules that stay in force:** FP (engine rules, state, tests, CI, both addenda), `plan_MUSIC_KIT.md` (**MK**: tune text 2.2, sequencer
2.3, generator 2.9, goldens 5.1) and `plan_MUSIC_SLIDE.md` (**MS**). The console's own Music tool keeps its "no MIDI export" rule.

**Tracking:** ROADMAP section "Music Generator Plugin" and the TODO item of that name.

## 0. Summary

1. **Name: Hearthbox.** It sits beside Cinderbox, and "Hearth" is already the first preset of the Music tool. One web search found no
   audio product of that name; that is not a trademark search. Code folder `examples/music_plugin/`, so the name can still change.
2. **The three hard parts are settled by probes:** the console's sequencer runs unmodified inside a plugin instance, it can jump to any
   place in the project and be in exactly the state of a play-through, and the whole generator runs as compiled Ember with the same
   result as the JavaScript on 20,000 tunes.
3. **The tune text is the tune.** It is saved in the project. Mood, seed, rolls and locks are the recipe that wrote it, saved beside it.
   What one wants to automate (levels, mutes, filters, transpose, section) are parameters.
4. **MIDI goes out two ways,** and the `.mid` file (drag or save) is the one to rely on. Live notes work where the host takes them.
5. **The "Console" sound is Ember Pocket's, bit for bit.** It uses the console's own synth code, and a test compares the two outputs. "Studio" adds
   cheap extras.
6. **The filters are the whole cost.** The synth takes half a percent of a core; each filter 3 to 11% in Eco.

## 1. What the probes showed

Sources in `docs/planning/music_plugin/probe/`, kept as the starting point for M1 and M2. x64, 2026-12-22, on a busy machine.

| Question | Probe | Result |
|---|---|---|
| Can `console/core/console_music.inc` run once per plugin instance, unmodified? | `seq_probe.cpp`: the file is included in one plugin source file, with a small `Device` of our own behind `g_dev` | Yes. All 22 pinned event streams (16 goldens, 6 presets) have their pinned hashes |
| Can it jump to any step? | Work out the section and order position by bar arithmetic, start 8 bars early, run silently up to the step | 30,600 random jumps in 102 tunes (28 with sections, 52 with `vary`): the next 64 steps equal the play-through every time. **Control:** with no run-up 42 jumps fail. Median 7 us, 99% under 13 us, so it can happen in the audio call |
| Can the MIDI note, the part and the length be read out? | The same helpers of the same file, asked after each step | 3.36 million notes, no mismatch |
| Does the generator work in Ember? | `music_gen.ember`: all of MK 2.9 with the voice pass, through FP's `ember_aot` with no change to it | 20,000 parameter sets, goldens and presets included, equal the JavaScript (the voice pass changed 2,021 of them). **Control:** one changed table value makes 1,847 differ. Median 47 us a tune, 99% under 1.7 ms |
| What does it cost? | `pocket_audio.hpp` and the compiled filters, one channel, 48 kHz, CPU time, best of 9 | 5 voices and the compressor: 0.46% of a core. Filters in section 9 |

**Why nothing in `console/core` is edited:** a change there means new web modules and a new stamp. Including the file costs nothing
and can never drift from the console.

**Traps found on the way:**
- `vst3_abi.hpp` has a helper `ProcessContextRequirements` that fills in the wrong bits (it uses the state flags). Use the enum of
  `plugin_shell/vst3_view_abi.hpp`. With the wrong bits a host may leave the play position empty.
- The console's compressor counts in groups of 32 samples from its start. Comparisons and renders must start it at the same phase.
- The synth's wavetables and compressor derive from Chromium. Their BSD notice (`THIRD_PARTY_NOTICES.txt`) must be in the download.

## 2. The instrument

### 2.1 Form

- `Hearthbox.vst3`, a bundle of its own beside `Cinderbox.vst3` (FP's build status gives the reason). Category `Instrument|Synth`,
  vendor `Ember`, one new class id that never changes.
- **In:** one event bus, 16 channels. No audio input.
- **Out:** six stereo audio buses and one event bus named "MIDI Out".

| Bus | Type | Active at first |
|---|---|---|
| Mix | main | yes |
| Lead, Bass, Arp, Chords, Drums | auxiliary | no |

- **The switch is ours, not the host's.** Parameter "Outputs": *Mix* sends everything to the main bus and the five others stay silent;
  *Separate* sends each part to its own bus, and the main bus carries nothing twice. Reason: hosts differ in when they activate buses,
  and a plugin that guesses gives a doubled or a missing part.
- 32-bit and 64-bit audio. Stereo only on every bus; other layouts are refused.

### 2.2 The signal path

```
tune text -> sequencer -> steps -> [part voices] -> [filter] -> level, pan -+-> sum -> output -> safety stage -> Mix
                              \                                             +-> (Separate) safety stage -> the part's own bus
                               +-> note events (MIDI Out)
```

- Parts are mono up to their filter, so a filter costs one channel, not two. Pan comes after it.
- **One safety stage per bus in use** (FP addendum 2, `safety_limiter.hpp`, unchanged): the last thing before every output, with one set
  of controls. A filter that howls on its own bus is held there too.
- **Latency is constant:** the console compressor's pre-delay (6 ms), 35 samples for a filter, 64 for the safety stage. 387 samples or
  8 ms at 48 kHz. Every path is padded to it in every setting, for FP's reason.
- Silence, bypass, block sizes, no allocation in the audio call: as FP 2.3, 2.4 and 5.3. Bypass is silence and all notes off.
- Nothing is ever allocated in proportion to the sample rate: tables and noise are built for 22.05 to 192 kHz and clamped beyond
  (Steinberg's validator tries 1.2 MHz). Building takes 14 ms at 48 kHz, 67 ms at 192 kHz, on activation, shared by all instances.

## 3. The clock

**The console** counts 60 ticks a second, and a step (a 16th note) lasts `tps` ticks. **The plugin** turns this round: a step is a
quarter of the host's beat, and a tick is a step divided by `tps`. So `tps` still shapes the arpeggio and the note gaps, and the host
sets the speed. At a project tempo of `900 / tps` both are the same thing.

1. **Position.** `x = (projectTimeMusic - origin) * 4 * speed`. Step `n` starts at sample `(n - x) * 60 * rate / (tempo * 4 * speed)`,
   rounded up as the console does, with a guard of a millionth of a sample.
2. **Every block starts from the host's position,** so errors never add up. If the position is within an eighth of a step of what the
   last block predicted, play goes on and the step counter decides what is next: a tempo ramp can neither skip a step nor play it twice.
   A step that falls just before the block plays on its first sample.
3. **Anything further off is a jump:** sounding voices fade in 5 ms, all MIDI notes end, the sequencer jumps (section 1). A note that
   began before the new place is not started late; a chord that spans it is.
4. **Loops.** Steinberg's text says a host *may* cut the block at the loop point and that this "is not mandatory". So a block that
   crosses the end of an active loop is continued from the loop's start inside the block. A host that did not mean that shows up as a
   jump in the next block, and rule 3 repairs it.
5. **Tempo changes** arrive with each block. Note ends are kept in beats, so they move with the tempo. Glide stays in milliseconds (MS D7).
6. **Before zero** (count-in) there is silence. **Stopped** means silence and all notes off, and the tails ring out.
7. **Rendering** runs the same code. The result depends only on the position, the parameters and the saved state, never on real time;
   the synth, the filters and the compressor's phase are reset when play starts. What is heard is what is rendered.
8. **The tune is 4/4.** In a project with another time signature it keeps its own bars of 16 steps, and the window says so.
9. **No tempo or position from the host:** the tune's own `tps` and a counter of our own. The same clock serves the LISTEN button, which
   plays the tune while the host is stopped. It gives way when the host starts and is ignored while rendering.

| Parameter | Choices |
|---|---|
| Speed | half, normal, double |
| Start | *Project* (bar 1 of the tune is bar 1 of the project) or *From play* (it begins at the bar where play was pressed) |
| Change | when a new tune takes over: at once (the console's rule), next bar (default), next pass |
| Arp grid | *Console* (`tps` ticks, slightly uneven) or *Even* (the same number of notes, evenly spaced) |

Note lengths are the console's: `floor(steps * step length) - 20 ms`, at least 30 ms. The console's 2-second limit holds in the Console
sound only; at slow tempos a Studio note may last its full 16 steps.

## 4. Making a tune

### 4.1 The generator in Ember

- **`examples/music/music_gen.ember`**, from the probe: integers, plus the few floating-point sums of the voice model. Compiled by
  `ember_aot` into the plugin; it needs no JIT and no host permission. The tool gets one option for the name of the entry function.
- **Pinned:** the 16 `printFnv` and `eventsFnv` of MK 5.1, the six preset hashes of MK 2.10, and a committed hash over 20,000 random
  sets written by the JavaScript. CI also runs the JavaScript itself against the Ember code. `GEN` stays 1; neither side changes alone.
- It runs in the window's thread when a button is pressed. It never runs in the audio call and never when a project opens.
- C++ around it: `printText` (the pinned text form) and the lock and reroll rules of `reroll` and `retargetTune` in `music_kit.js`.

### 4.2 What is a parameter and what is saved with the project

| Thing | Where | Why |
|---|---|---|
| The tune text (up to 4,096 bytes: five sections, order, vary, slides) | project state | it *is* the tune; opening a project must not depend on a generator |
| Mood, seed, rolls, bars, drums and arpeggio on or off, slides, locks: one recipe for each section | project state | a changed seed rewrites text, which is no job for the audio call. Automating it would make renders differ |
| Key, mode, `tps`, lead wave | in the text, set from the window | part of the tune |
| Transpose, Mode override, Section, Vary per part | parameters, automatable | the sequencer already has these live controls and they are cheap |
| Levels, pan, mute, solo, sounds, filters | parameters, automatable | the mix |

- **New seed** makes a new tune and keeps the locked parts, text and all. **Reroll** remakes one part and leaves the others alone.
  Rerolling the chords re-fits the lead to them unless the lead is locked. Locks: lead, bass, arp, chords, drums.
- **Undo:** the last 50 texts, with their recipes.
- **Telling the host that the project has changed:** `IComponentHandler2::setDirty`, plus a hidden counter parameter for hosts without it.
- **Hand edits are kept as text.** The page then shows EDITED beside the recipe, and an edited part is locked by itself.

### 4.3 Beyond the console's generator

These add lines or marks *after* the pinned generator has run. With both off the text equals the Music tool's.

- **Slides** (Off, Few, Many; Few for new tunes, Off in the six console presets). The generator never writes `~`, so a small pass does.
  A sixth random stream (`lane` 5, its own roll) visits every lead note but the first that follows a note of 2 steps or more with no rest
  between them, on another degree at most 7 away. It always draws `rnd(4)`: Few takes 0, Many takes 0 and 1. A chosen note gets `~` on the step before it.
- **Vary** (on for new tunes) writes `vary` lines, then in the text for anyone to change: lead `every 8 for 8 mode motif`, bass
  `every 8 for 4 mode drift`, arp `every 8 for 4 mode ornament`, drums `every 7 for 1 mode fill`. The bar number comes from the project
  position, so bar 57 always sounds like bar 57. Defaults are to be judged by ear.
- **Sections:** the MAKE page works on MAIN or one of four more (`b` to `e`). Each has its own recipe and shares key and mode unless
  changed. The order strip (`A A B A`) writes the `order` line.

## 5. The parts

| Part | Notes from | MIDI channel |
|---|---|---|
| Lead | `lead` row, slides from `~`, one legato voice | 1 |
| Bass | `bass` row | 2 |
| Arp | `arp` row | 3 |
| Chords | the bar's triad from the `chords` row, held for the bar. **New:** the console never sounds it, so its level is off in Console presets | 4 |
| Drums | `drums` row: kick, snare, hat | 10 (36, 38, 42) |

### 5.1 Sound

**Console** (the default). The console's own voice code, tables, 8 shared voices with its stealing rule, and its compressor. With every
part at 0 dB, centre, unmuted and without a filter, the output must equal Ember Pocket's **bit for bit** (`hb_console_sound`). Moving any of those works too; it is
then the console's sound through a mixer. How: the voice code moves out of `AudioScheduler` into `console/native/pocket_voices.hpp`,
used by both, and voices are summed in the console's order. `console/native` is not in the web modules, and the native synth's tests must
stay unchanged. No second copy that can drift.

**Studio.** No console compressor, voices of its own for each part (so nothing is stolen), and a few cheap things: per tonal part Wave
(from the tune, square, pulse, triangle, saw), Octave, Voices (1 to 3) with Detune, Sub (a triangle an octave below), Attack, Length and
Vibrato. Drums: Kit (Console, Tight, Deep), Tune, and a level for kick, snare and hat. A voice costs about 0.07% of a core. No reverb,
delay or samples: the project has those.

### 5.2 Filters

- One filter per part: the four of Cinderbox, from the same scripts and the same compiled code (`fp_aot`), with the same numbers in the
  list (64 positions, 63 kept for "My script").
- Controls: Filter, Cutoff, Resonance, Drive, Level, Mode, Shape (the filter's own extra: Howl Character, Cascade Comp, Prism Morph,
  Squelch Comp), **Env** (how far each note opens the filter, -4 to +4 octaves) and **Env Decay**. Env is new and is what makes a bass
  speak. It is worked out every 32 samples; a slid note does not restart it.
- Switching fades as in FP 2.3. A part that is silent stops its filter.
- **Quality: Auto means Eco here** at every sample rate, because five filters may run. Good is a choice.

### 5.3 The parameter list: 125, ids fixed (FP 2.5's rules and test)

| Ids | Parameters |
|---|---|
| 1, 3, 5, 6, 7, 8 | Bypass, Output, Quality, Limiter, Ceiling, Release: the same ids as in Cinderbox |
| 20 to 31 | Run, Speed, Start, Change, Section (Order, Main, B to E), Keys, Transpose (-24 to +24), Mode (from the tune, or one of 8), Sound, Outputs, MIDI Out, Arp Grid |
| part + 0 to 4 | Level, Pan, Mute, Solo, Vary (chords have no Vary) |
| part + 10 to 18 | Filter, Cutoff, Resonance, Drive, Filter Level, Filter Mode, Shape, Env, Env Decay |
| part + 30 to 37 | Wave, Octave, Voices, Detune, Sub, Attack, Length, Vibrato (not for drums) |
| 1050 | Lead Glide (from the tune, or 0 to 1000 ms) |
| 5060 to 5064 | Kit, Tune, Kick, Snare, Hat |

Part is 1000 Lead, 2000 Bass, 3000 Arp, 4000 Chords, 5000 Drums. Lists that may grow have 64 positions from the start. The hidden change
counter of 4.2 is extra. Automation is applied every 32 samples; Section, Transpose and Mode take effect at the next step.

## 6. Incoming notes

Without any note the tune simply plays with the project. Parameter "Keys":

| Choice | A key pressed |
|---|---|
| **Key** (default) | sets the tune's key to that note, whatever the octave, from the next step; it stays until the next one |
| Transpose | moves the tune by the distance from middle C, octaves included; it stays |
| Trigger | the tune starts at its top on that sample, moved as above, and stops when the key is let go. The project position is not used, the tempo is |
| Play lead | the note sounds with the lead's sound and filter, legato notes slide, and the tune's own lead rests meanwhile |
| Off | nothing |

With several keys held, the last one counts. Stopping the project clears the held key.

## 7. MIDI out

### 7.1 What goes out

- Notes on the channels of section 5, velocity from the part's volume in the tune, after `vary`, transposition and mute. Levels, sounds
  and filters do not change them.
- **Slides are overlapping notes:** the old note ends 10 ms after the new one starts, which a mono synth in legato mode plays as a slide.
- The arpeggio goes out as played. In the Even grid it falls on clean fractions of a 16th.
- Every note that starts also ends: on stop, jump, mute, tune change, bypass and with MIDI Out switched off.

### 7.2 The two ways

1. **A `.mid` file.** Format 1, 480 ticks a beat, a track for tempo (the project's) and time signature, then one named track a part. One
   button for the whole tune and a grip on each part. Length: one pass of the order, or 8, 16, 32 or 64 bars, starting at the bar shown.
   - **Drag** from the window into the project, or **Save** to the player's folder with a button that shows the file. Same bytes.
   - Windows: `DoDragDrop` with a temporary file (`CF_HDROP`), macOS: a dragging session with a file URL. Linux: Save only.
   - FL Studio is reported to refuse the drag unless `IEnumFORMATETC::Next` fills in `pceltFetched`. The interface calls that optional;
     we always fill it in.
2. **Live events** on the "MIDI Out" bus, sample-accurate, for recording on another track or playing another instrument.

### 7.3 What the hosts are known to take

**D** documented by the maker, **P** another plugin maker's instructions, **R** reported by users or developers, **B** believed. *x* after a
mark: read only as a search excerpt. **None of this can be tested on this machine.**

| Topic | Cakewalk / Sonar | Cubase | FL Studio |
|---|---|---|---|
| Live notes from a VST3 instrument | "Enable MIDI Output" in the plugin window's VST3 menu, on by default for synths, kept per instance; then choose the plugin as another track's input (R x) | The plugin's event bus appears as an input of a MIDI track. Recording works with some instruments; one maker's VST3 version stayed silent where its VST2 worked (R) | **Assume no.** A maker called it a known fault of FL Studio with VST3 in 2018 (R), and no notice of a fix was found. The wrapper has MIDI port fields (D), without a word on VST3 |
| A `.mid` file dropped on the project | Conflicting reports for drags from a plugin window (R x); from Explorer it works (R x) | Works; a drag from Explorer fails when Cubase runs as administrator (R) | From its Browser onto the Channel Rack, the Piano roll or the desktop (D), with "Create one channel per track". From a plugin: works when 7.2's detail is right (R) |
| Several outputs | "Instrument Track Per Output" when adding the synth (P) | Studio, VST Instruments, "Activate Outputs" (P) | "Auto map outputs" in the wrapper (D). One VST3 instrument's outputs did not work in FL Studio 21 (R x) |
| Loop inside a block | allowed by the format, not required (D, Steinberg) | same | same; block sizes vary (FP 4) |

**So:** separate outputs are supported everywhere on paper and worth building; Mix is the default. The file is what the instructions
explain first. For FL Studio they mention only the file until a hand test shows more.

## 8. The window

Hearthbox uses the shell's window, controls, preset browser and code screen as they come from `feat/filter-plugin`, by merging. It brings
its pages as an Ember menu script like Cinderbox's, on the same canvas (320 x 288), palette and fonts. Until that lands, a plain C++
`Screen` with the MAKE page stands in (M2), as Cinderbox did. We add one shared file for dragging a file out, one for each system.

Always visible: the flame (moves with the level, SAFETY light), the tune's name, bar and section, LISTEN, and the page tabs.

```
MAKE                                      PARTS                                    PATTERN
+------------------------------------+    +------------------------------------+   +------------------------------------+
| HEARTH            BAR 5  MAIN   |> |    | LEAD  M S  [====|--] PAN  FILTER   |   | MAIN  BARS 1-2        < >   EDITED |
| MOOD  CALM TENSE UPBEAT WISTFUL    |    | BASS  M S  [===|---]  o   SQUELCH  |   | b |        __                      |
| KEY  F     MODE  PENTATONIC        |    | ARP   M S  [==|----]  o   -        |   |   | ==__  /  ==                    |
| SEED 000001  [NEW SEED]  [UNDO]    |    | CHRD  M S  [-------]  o   -        |   | 0 |     \_/      ===  <- slides    |
|                                    |    | DRUM  M S  [====|--]  o   -        |   | BASS r.......f.......              |
| LEAD   [REROLL] [LOCK]  SLIDES FEW |    +------------------------------------+   | ARP  3...............              |
| BASS   [REROLL] [LOCK]             |    | BASS: WAVE TRI  VOICES 1  SUB 0    |   | KICK x.......x.......              |
| ARP    [REROLL] [LOCK]  ON         |    | CUTOFF  RESO  DRIVE  ENV  DECAY    |   | SNAR ........x.......              |
| CHORDS [REROLL] [LOCK]  0 5 3 4    |    |  (o)    (o)   (o)   (o)   (o)      |   | HAT  x...x...x...x...              |
| DRUMS  [REROLL] [LOCK]  OFF        |    | VARY ON                            |   | CHORDS  0   5                      |
| SECTIONS  A A B A    [DRAG MIDI]   |    |                  [DRAG THIS PART]  |   | NOTE  SLIDE  ERASE     VARIED BAR  |
+------------------------------------+    +------------------------------------+   +------------------------------------+
```

- **MAKE:** everything of 4.2. Choosing a mood, key or mode remakes the unlocked parts at once.
- **PARTS:** a strip for each part; the chosen one opens below with its sound and filter.
- **PATTERN:** two bars at a time, the playing step lit. The lead and bass are drawn as notes and a slide as a slanted line. A click
  changes the text by the Music tool's rules (`editCell`, `fixSlides`), checked against vectors written by the JavaScript. In a bar that
  `vary` has changed, the played notes are drawn over the written ones, dimmed.
- **TUNE:** the text on the shared code screen, with the line that plays now lit. Edited the way that screen allows: in the player's own
  editor with reload on save (FP 6.8), or in the window if the shell offers it by then. The file is `<name>.tune` in the player's
  `Hearthbox` folder (FP 6.8's places). An error shows the console parser's own message at its line, and the last good tune plays on.
- **PRESETS:** the shared browser. The six of the Music tool in the Console sound, note for note, and about ten Studio ones with
  filters, slides and vary, under names of our own. A preset is a text file: `name = value` lines, then the tune text.

## 9. Cost

Measured as in section 1, one channel, percent of one core of a Ryzen 7700X:

| | Howl | Cascade | Prism | Squelch |
|---|---|---|---|---|
| Eco | 3.5 | 5.2 | 10.8 | 7.3 |
| Good | 8.8 | 12.1 | 21.5 | 16.4 |

- The rest (sequencer, 20 voices, mixer, safety stages) should stay under 3%.
- **Gates, by hand on a quiet machine:** Console presets under 1%, every Studio preset under 12%. A preset with Squelch on the bass and
  Howl on the lead is at 11% today. The speed work on `feat/wasm-backend` makes the filters 1.3 to 1.4 times faster on x64 and arrives
  by merging.
- Five Eco filters can still reach 18 to 54%. The window shows the real cost for each part, as in Cinderbox.

## 10. Code

| Place | What |
|---|---|
| `examples/music/music_gen.ember` | the generator |
| `examples/music_plugin/seq.*` | the shim around `console_music.inc`, jump, note read-out. The current device is a `thread_local` pointer; some systems allocate it on a thread's first use, which the allocation test allows once |
| `clock.hpp`, `parts.*`, `engine.*`, `midi_file.*` | sections 3, 5, 2.2 and 7.2. `clock.hpp` is plain arithmetic with no host types, so it is tested alone |
| `make.*`, `music_params.*`, `music_state.*` | sections 4 and 5.3. State: magic `HBXS`, chunks `PARM`, `TUNE`, `MAKE`, `VIEW`, FP 2.6's rules |
| `music_plugin.cpp`, `music_menu.ember` | component, factory, pages |
| `tests/` | section 11, with a test host `music_host` built on `plugin_shell/host/host_platform.hpp` |

- **Handover to the audio call:** the window's thread parses the text into a fixed-size tune (3.2 KB) and passes it through a
  three-slot exchange. The audio call takes it at the moment "Change" says.
- **Shared files touched:** the root `CMakeLists.txt` (one `add_subdirectory` after the filter plugin), the workflow, `ember_aot` (one
  option), `pocket_audio.hpp` (voice code moved out), the interface header (additions only). `plugin_host.cpp` and the shell's window,
  controls and code screen belong to the Cinderbox job and are not edited here.
- **New interface ids** (`IComponentHandler2`) are written from the public description. CI compares them with the SDK checkout that is
  already on the runner for the validator.

## 11. Tests

FP 8.1 applies: every test has a control that must fail, and gates use exact results.

| Test | Checks | Control that must fail |
|---|---|---|
| `hb_gen_equal` | Ember generator = goldens, presets, 20,000 random sets; in CI also = the JavaScript run live | one changed table value |
| `hb_make` | locks keep their rows byte for byte; reroll and new seed = the JavaScript's; slides obey MS 3.1 and have a frozen hash; print and parse round trip | a lock that is ignored |
| `hb_seq_equal` | the shim's streams = every pinned stream of `console/tests/music` | one tick more in a step |
| `hb_seek` | jump = play-through, for all pinned and cart tunes, every parameter override | no run-up. It needs the cart tunes: on the 22 pinned ones alone it does not fail (0 of 6,600) |
| `hb_clock` | at `900 / tps` BPM the steps fall on the console's samples (`tick_offset`); any split of the blocks gives the same steps; ramps; loops with and without the host cutting the block; jumps; before zero | a step placed at the block's start; a loop end that is ignored |
| `hb_console_sound` | Console output = the console's sequencer and `AudioScheduler`, bit for bit, at 44.1, 48 and 96 kHz | two voices summed in the other order; one part at -0.1 dB |
| `hb_render` | the same range rendered twice, live and offline, in odd block sizes: the same bytes | phase of the compressor not reset |
| `hb_midi` | live events = file = sequencer; every note ends exactly once; slides overlap; the file is read back by a separate small Python reader | one lost note end |
| `hb_keys` | the five choices of section 6, sample-exact start of Trigger | the octave ignored in Transpose |
| `hb_outputs` | Separate buses add up to Mix (Studio, safety stage at rest); no part on two buses | a part left on the main bus |
| `hb_text` | the 98 bad texts of MK 5.1 give the console's messages; the last good tune plays on | hand over without parsing |
| `hb_edit` | the pattern editor = `editCell` and `fixSlides` on vectors | one rule left out |
| `hb_params`, `hb_state`, `hb_no_alloc`, `hb_instances`, `hb_safety`, `hb_view`, `hb_pages`, `hb_names` | as FP 8.2 and its addendum 2, for this plugin; safety on every bus, with a filter that returns NaN | as there |

**Outside checkers:** Steinberg's validator and pluginval on `Hearthbox.vst3` too, both advisory as today and read by a person.

**CI:** the existing `filter-plugin.yml` also runs on `feat/music-plugin`, builds both plugins, runs `ctest -R '^(fp|hb)_'`, checks imports
and names of both, and puts both into one zip a system with one READ ME and `LICENCES.txt`. The sanitizer jobs run both hosts.

**By hand, in real hosts** (one page each): scan; play, stop, loop, jump, tempo change; save and reopen; render and compare by ear; drag and
save the `.mid`; record the live notes; separate outputs; and **does the host render or freeze an instrument track that has no clip on
it?** If it does not, the READ ME says to put one long note there, which the Key mode is made for.

## 12. Stages

Breadth first: after M2 it makes music in a project. Each stage is a few commits, pushed to `feat/music-plugin`, CI green.

| Stage | Content | Done when |
|---|---|---|
| **M0** | Bundle, component with its buses, parameters, state, test host, both plugins in the workflow | It loads as an instrument on the three systems and the validators accept it |
| **M1** | Shim, clock, Console sound | A preset plays in time; `hb_seq_equal`, `hb_seek`, `hb_clock`, `hb_console_sound`, `hb_render` pass |
| **M2** | Generator, recipe, locks, slides, vary, sections; the plain MAKE page | A tune can be made, rerolled, saved and reopened in a host; `hb_gen_equal`, `hb_make` pass |
| **M3** | MIDI file with Save, live events, incoming notes | `hb_midi`, `hb_keys` pass |
| **M4** | Mixer, filters with Env, Studio sound, separate outputs, safety stage per bus | `hb_outputs`, `hb_safety` pass; costs written into section 9 |
| **M5** | Merge the shell from `feat/filter-plugin`; the five pages as a menu script; drag; presets | Page pictures looked at; view tests pass on Windows and macOS |
| **M6** | One download with both plugins, READ ME, licences, the hand-test pages | The zips are ready to try |
| Later | Own scripts as part filters; `.mid` in; pitch-bend slides; swing; 3/4; a lead made of the player's own notes | |

M0 to M4 do not wait for the window. If the shell is late, M5's pages start from the plain page.

## 13. Risks

| Risk | Answer |
|---|---|
| FL Studio gives no live MIDI | The file is the main way; the drag detail in 7.2; Save always works |
| The host's position is wrong or late in some call | Rule 2 and 3 of section 3 recover within a block; a log that is off by default records the host's calls (FP 10) |
| Moving the voice code changes the console | Its native audio tests must give the same numbers before and after, in the same commit |
| The Cinderbox job edits the same files | The list in section 10 is short; merge `feat/filter-plugin` at M0 and before M5 |
| Default vary and slide amounts sound wrong | They are text and one table; the user's ear decides after M2 |
| 125 parameters crowd the host's list | Grouped by part in name and order; the window shows five pages, not a list |

## 14. Decisions made here (each can be changed by saying so)

| # | Decision | Default |
|---|---|---|
| D1 | Name | Hearthbox |
| D2 | First sound of a new instance | Console, preset Hearth |
| D3 | Seed, mood and rolls are not automatable | project state |
| D4 | A pressed key | sets the tune's key |
| D5 | Outputs | Mix; Separate is a switch |
| D6 | Filters inside this plugin | Eco |
| D7 | New tunes get a few slides and `vary` lines; the six console presets do not | yes |
| D8 | The generator's JavaScript stays the reference for the web tool | yes; one golden set for both |

## 15. Sources

Read on 2026-12-22. FP section 12 holds the general ones.

- Steinberg: [ProcessContext](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1ProcessContext.html) (blocks at a loop point, position, cycle)
- Image-Line: [plugin wrapper](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/wrapper.htm) (ports, "Auto map outputs"),
  [MIDI import](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/automation_midiimport.htm)
- FL Studio and VST3 notes out: [a plugin maker's forum, 2018](https://forum.scalermusic.com/t/midi-routing-fl-studio-vst3/60)
- FL Studio and dragging: [Steinberg's forum](https://forums.steinberg.net/t/drop-source-doesnt-work-on-fl20-and-windows-7-for-me/840328)
- Cubase: [event output against MIDI out](https://forums.steinberg.net/t/cubase-12-no-midi-out-option-for-vst3-instrument-captain-plugins-epic/882246),
  [recording an instrument's sequencer](https://forums.steinberg.net/t/record-vst-instrument-sequencer-output-to-midi-track/805613),
  [dragging and administrator mode](https://forums.steinberg.net/t/midi-drag-drop-in-cubase-7-5/635870)
- Cakewalk: [MIDI out](https://discuss.cakewalk.com/topic/17461-midi-out) and [dragging from a plugin](https://community.native-instruments.com/discussion/comment/231906) (excerpts only)
- Several outputs: [Toontrack's instructions for Cubase and Cakewalk](https://www.toontrack.com/faq/how-do-i-route-multichannel-outputs-from-my-toontrack-plug-in-to-my-daw)

## Appendix A. Running the probes

`W` is the worktree, `B` a build of the same commit with `EMBER_BUILD_VST3=ON`, `A` is `$W/examples/filter_plugin/aot`. Run in an empty folder.

```
# the sequencer: pinned hashes, jumps, note read-out
g++ -std=c++17 -O2 -I$W/src -I$W/console/core $W/docs/planning/music_plugin/probe/seq_probe.cpp -o seq_probe
./seq_probe $W/console/tests/music/*.tune          # the 102 tunes also held every tune text found in console/carts

# the generator: JavaScript writes expect.txt, the compiled Ember code is compared with it
node $W/docs/planning/music_plugin/probe/gen_js.cjs $W/web/console/music_kit.js 20000
$B/examples/filter_plugin/ember_aot $W/docs/planning/music_plugin/probe/music_gen.ember music_gen music_gen.gen.cpp
g++ -std=c++17 -O2 -I$A -I$W/src -I$W/extensions/audio -I$W/extensions/math $W/docs/planning/music_plugin/probe/gen_run.cpp \
    music_gen.gen.cpp $A/aot_instance.cpp $B/libember_ext_audio.a $B/libember_ext_math.a $B/libember.a $B/libember_frontend.a \
    $B/libember.a $B/libember_frontend.a $B/libember_ed25519.a -lpthread -o gen_run
./gen_run
```

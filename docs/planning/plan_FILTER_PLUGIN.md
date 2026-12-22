# plan_FILTER_PLUGIN: the four Ember filters as one VST3 plugin with an Ember Pocket menu

**Status:** plan, 2026-12-22. Branch `feat/filter-plugin`, started from `feat/filter-lab` 5171658. Line references are
to that commit. Nothing here is shipped code. The probes in Appendix A were built and run.

**The request (2026-12-22, verbatim):** "I want you to bundle all of our cool filters we made into a standalone VST
plugin with a cool Ember game console style menu." The hosts are Cakewalk/Sonar and Cubase first, and FL Studio. The
builds are Windows and macOS; the Mac build may be finished on a Mac later. It is meant for musicians who may also
program, so the plugin lets them into the code. "The player" below is the person using it.

**Tracking:** ROADMAP section "The Filters as a VST3 Plugin with an Ember Pocket Menu" and the TODO item of that name.

## 0. Summary

1. **One file, four filters.** Howl, Cascade, Prism and Squelch in one `.vst3`. Nothing else to install.
2. **The main risk is settled for the built-in filters.** They do not use the JIT inside the music program. Ember's own
   emitters compile them when the plugin is built, and the code is linked into the plugin like any other code. A probe
   did this for all four filters on x64 and ARM64: the output equals the JIT's **bit for bit**, each instance keeps its
   own state, and `src/` needed no change (section 3).
3. **The JIT is used only for the player's own scripts.** Windows allows it. On macOS the host decides, and no public
   source says what Cubase or FL Studio allow. Where it is refused, such a script passes the sound through unfiltered
   and says so. The built-in filters are unaffected.
4. **The menu is an Ember script** drawn with the console's palette, font and sprite format. A mock runs today on the
   console runner (picture in section 6).
5. **The code side in the first version:** read the running filter's source in the window, open a copy in one's
   own editor, save, and hear it. Typing in the plugin's window comes later.
6. **Speed is now the largest risk.** In stereo at 48 kHz the filters take 18 to 36% of one core of a fast desktop
   (Ryzen 7700X) at full quality. That is too much to release. The job on `feat/wasm-backend` is making the same code
   faster, and this plan sets a gate on its result (section 2.7).
7. **Two real errors were found in our VST3 header** (section 1.3). Our own tests could not see them, because the tests
   use the same header. So outside checkers join the CI.

## 1. Ground truth

### 1.1 What exists

| Part | State |
|---|---|
| `examples/vst3_wrapper/vst3_abi.hpp` | Our own VST3 interface header, 1,173 lines. No window interfaces: `IPlugView` is an empty class |
| `vst3_ember_processor.*` | One script per plugin, chosen by an environment variable or a path from the build machine. Stereo only. `createView` returns nullptr |
| `audio_pipeline.*` | Compiles a script (lexer to machine code) and runs it. Being edited on `feat/wasm-backend` |
| Hot reload | A watcher thread, a swap at a block boundary, a 64-sample crossfade |
| `examples/filters/*_vst.ember` | The four filters, one file each. Ids 0 to 3 and 5 to 8 mean the same in all four; 4, 9 and 10 belong to each filter |
| `tools/filter_lab` | Measures a filter script against its circuit |
| Console | 160x144, 16 colours, a 3x5 font (capitals only), sprites as text. One console per process (`device()` is a static) |

### 1.2 Speed of the shipped filters

One channel, 48 kHz, 512-frame blocks, one core of a Ryzen 7700X, today's JIT options. Measured with `filter_bench` from
`feat/wasm-backend` while other jobs were running. **Double these for stereo.**

| Filter | Eco (Quality 0) | Good (Quality 1) |
|---|---|---|
| Howl | 0.80 us a sample, 3.8% | 1.91 us, 9.2% |
| Cascade | 1.15 us, 5.5% | 2.61 us, 12.5% |
| Prism | 0.97 us, 4.7% | 2.05 us, 9.9% |
| Squelch | 1.76 us, 8.4% | 3.72 us, 17.8% |

Code compiled ahead of time costs about the same as the JIT's: it is the same code. `plan_WASM_BACKEND.md` 1.2 (on that
branch) counts 10 to 14 times fewer ARM64 instructions for a C++ version of the same filters, so there is room.

### 1.3 Defects found while reading

| # | Defect | Effect in a real host | Where |
|---|---|---|---|
| W1 | `kIsBypass` is `1 << 15`. The real value is `1 << 16`; `1 << 15` means "program change" | A bypass parameter would be treated as a preset selector | `vst3_abi.hpp`, `ParameterInfo` |
| W2 | On Windows the error codes use the non-Windows numbers (`kNotImplemented` 3, `kInvalidArgument` 2, `kNoInterface` -1). Real: `0x80004001`, `0x80070057`, `0x80004002` | A host that tests for failure the Windows way reads 2 and 3 as success | `vst3_abi.hpp`, the `tresult` enum |
| W3 | The output is flagged silent whenever the input is silent | A host may drop a ringing or self-oscillating filter while it still sounds | `vst3_ember_processor.cpp`, end of `process` |
| W4 | Only stereo is accepted | Mono tracks fail or are bypassed | `setBusArrangements`, `process` |
| W5 | A latency change is never reported to the host | Tracks drift apart after a Quality change | no `restartComponent` call |
| W6 | Scripts get raw memory access: `load_f64(5, 0)` compiles inside `@realtime` code | A script can crash the music program | `PERM_FFI` with the raw natives of `ext_audio` |
| W7 | A trap with no checkpoint calls `abort()`, and the memory failsafe aborts the process unless it is turned off | Either one ends the music program | `vst3PipelineTrap`, `src/safety.hpp` |
| W8 | `ProcessContext` lacks three fields before `samplesToNextClock` | That field reads the wrong bytes. The filters do not use it | `vst3_abi.hpp` |

W1, W2 and W8 are fixed in the header in stage P0. W3 to W7 are avoided by the plugin's own engine. The old wrapper
stays as it is, because another job is editing it.

## 2. The plugin

### 2.1 Form and name

- **Windows:** one single file, `Cinderbox.vst3`. Steinberg calls the single-file form deprecated since 3.6.10, not
  removed. It is the simplest thing to copy, and older Cakewalk versions reportedly do not recognise the folder form.
- **macOS:** a normal `.vst3` bundle.
- **Inside:** the four filters as machine code, their source text, the menu script, fonts, icons and presets.
- **No libraries needed.** MinGW links libgcc, libstdc++ and winpthread statically. CI lists the imports and fails on
  any DLL that a clean Windows lacks. There is no console window, because it is a library.
- **Name: Cinderbox.** Alternatives: **Ember Hearth** and **Filter Carts**. A web search found no audio plugin called
  Cinderbox. It is not a trademark search. The code folder is `examples/filter_plugin/`, so the name can still change.
- **Category** `Fx|Filter`, vendor `Ember`. The class id is made once and never changes.

### 2.2 The signal path

```
in -> input gain -> [slot A] -> [slot B] -> output gain -> mix with dry -> out
```

- **Two slots in series.** Slot B is empty at first. Any filter fits either slot, also twice the same one.
- **Both slots are in the parameter list from the first version**, so projects never break when the second slot's page
  arrives.
- **Mono and stereo.** Mono to mono and stereo to stereo. Other layouts are refused, and hosts then offer stereo.
- **32-bit and 64-bit audio** both work; the scripts have both entry points.

### 2.3 Switching without a click

1. The new filter starts from a cleared state and listens for 5 ms unheard.
2. A 20 ms linear crossfade moves to it. Linear, because the two signals are closely related.
3. The old filter stops.

A further choice during a fade waits for its end; only the last one counts. Bypass, script reload and slot changes use the
same mechanism. The cost doubles for 25 ms. All filters of both slots are created when the plugin is activated (about
31 KB each), so nothing is allocated while audio runs.

### 2.4 Latency, tail and silence

- **Latency is constant.** "Good" delays by 35 samples a slot and "Eco" by none. The plugin pads every path to 70
  samples (1.5 ms at 48 kHz) and never changes it. Many hosts interrupt playback when latency changes.
- **Tail: infinite.** A filter near self-oscillation rings for as long as it likes.
- **Sleep.** When the input is silent and the output has stayed under -140 dB for 100 ms, the plugin stops calling the
  filters and flags the output silent. This keeps "infinite tail" cheap.
- **The silence flag is set only for output that really is zero** (fixes W3).

### 2.5 The parameter list

**Rules, enforced by a test:** an id never changes its meaning, range, curve or number of steps. New parameters are only
added at the end. A removed one stays and does nothing.

| Id | Name | Range | Default |
|---|---|---|---|
| 1 | Bypass | off, on (flagged as the host's bypass) | off |
| 2 | Input | -24 to +24 dB | 0 |
| 3 | Output | -24 to +12 dB | 0 |
| 4 | Mix | 0 to 100% | 100% |
| 5 | Quality | Auto, Eco, Good | Auto |

Slot A uses 1000 plus the number below. Slot B uses 2000 plus it. Host names start with "A" or "B".

| + | Name | Range | Default |
|---|---|---|---|
| 0 | Filter | 64 fixed positions: 0 empty, 1 Howl, 2 Cascade, 3 Prism, 4 Squelch, 63 "My script", the rest reserved | A: 1, B: 0 |
| 1 | Cutoff | 20 Hz to 20 kHz, logarithmic | 1 kHz |
| 2 | Resonance | 0 to 110% | 20% |
| 3 | Drive | 0 to 100% | 0 |
| 4 | Level | -24 to +12 dB | 0 |
| 100 | Howl Mode | Low, High, Both | Low |
| 101 | Howl Character | Classic, Late | Classic |
| 102 | Howl HP Cutoff | 20 Hz to 20 kHz, logarithmic | 80 Hz |
| 103 | Howl HP Peak | 0 to 110% | 0 |
| 200 | Cascade Mode | Low 24, Low 12, Band 12, High 24 | Low 24 |
| 201 | Cascade Comp | 0 to 100% | 0 |
| 300 | Prism Mode | Morph, Band | Morph |
| 301 | Prism Morph | 0 to 100% | 0 |
| 401 | Squelch Comp | 0 to 100% | 50% |
| 402 | Squelch Thin | 0 to 100% | 0 |
| 900 to 907 | Knob 1 to Knob 8 | 0 to 100% | from the script |

That is 51 parameters. The reasons:
- **Cutoff, Resonance, Drive and Level are shared** by the filters of a slot, so switching filters keeps the musical
  setting, and one automation lane works for all of them.
- **The filter selector has 64 positions from the start.** Hosts store a position between 0 and 1, so adding a fifth
  filter to a five-step list would move every saved choice.
- **Resonance** covers each filter's whole range. Prism's own maximum is 1.0, so 110% means 1.0 there.
- **Drive is shown in percent**, because the filters turn it into different amounts of gain.
- **Auto quality** is Good below 80 kHz and Eco above. It does not depend on rendering: what is heard is what is rendered.
- `CVDepth` is reserved in the scripts and is not exposed.

**Automation** is sample-accurate. Points from the host are joined by straight lines in steps of 32 samples. The scripts
smooth over 5 ms as well.

**Link to the scripts.** The build reads each script's `@param` lines and connects them by name. When a script renames or
drops a parameter, the build stops with a message. A changed range is taken over without any edit, so a fix to a filter
arrives by merging alone.

### 2.6 State and presets

- **State is a list of tagged chunks:** version, then parameters as (id, value) pairs, preset name, window settings and
  the source of the player's scripts. Unknown chunks and ids are skipped on load and kept on save.
- **Delay lines and filter memory are not saved.** A project should not open with a ringing filter.
- **Saving never touches a running script.** It reads atomics only.
- **Factory presets:** about 24, six per filter, named after sounds ("Vowel Bass", "Tin Radio", "Slow Dawn").
- **The player's presets** are small text files (`name = value`) in the user folder. Any editor can change them.
- Hosts also save their own preset files from the same state, with no extra work.

### 2.7 The speed gate

| Gate | Target | Today |
|---|---|---|
| Before release: stereo, one slot, 48 kHz, Auto quality, on this machine | **every filter at most 8% of one core** | 18 to 36% |
| Wanted | at most 4% | |

- The work that decides this is on `feat/wasm-backend`. The plugin uses the same emitters, so it gains by merging and
  rebuilding. In that job's current state its options take Squelch from 18.5% to 13.7% (one channel, on a busy machine).
- **If the gate is missed:** Auto then means Eco everywhere (8 to 17% today), Good stays a choice, and the notes say so.
  That is still usable on a handful of tracks.
- The window shows the real cost all the time (6.6).

## 3. Running Ember inside a music program

### 3.1 The question

The JIT needs memory that is first written and then executed. The host process decides whether that is allowed.

| Fact | Status |
|---|---|
| macOS: under the hardened runtime, `MAP_JIT` memory needs the entitlement `com.apple.security.cs.allow-jit`; without it the call returns an error | **Documented** (Apple) |
| macOS: the entitlement belongs to the process, so to the host's main program. A plugin cannot bring its own | **Documented** for the process; for audio plugins it is reported by developers |
| macOS: with only `allow-jit`, an app "can only create one memory region with the `MAP_JIT` flag". Ember makes one region **per function**, 20 for Howl | **Documented** (Apple). How strictly it is enforced is unknown |
| Cubase on macOS: which entitlements it has | **Not found in public sources** |
| FL Studio on macOS: the same | **Not found** |
| Some other hosts (Bitwig, Waveform, Studio One 4.5) grant executable memory | **Reported** on the JUCE forum |
| Reaktor 6.5 runs natively on Apple Silicon as VST3 and is described as having a machine-code compiler. Plug'n Script has a JIT and supports Apple Silicon | **Documented** by the makers. That their JIT runs inside Cubase and FL Studio is a **guess**, though a likely one |
| Windows: executable memory is allowed unless the process turns on Arbitrary Code Guard | **Documented** in descriptions of that setting |
| Cakewalk, Cubase and FL Studio leave it off | **A guess.** No source says otherwise, and plugins with JITs are common on Windows |
| Ember has no JIT for Intel Macs: the entry thunks exist for Linux x64, Windows and ARM64 only | Read in the code |

It is not certain to work everywhere. So the built-in filters must not depend on it.

**To settle it on a Mac** (one command for each installed host):

```
codesign -d --entitlements - "/Applications/Cubase 15.app"
codesign -d --entitlements - "/Applications/FL Studio 2025.app"
```

### 3.2 What the repo has, and why it is not enough

| Piece | What it does | Why it does not solve this |
|---|---|---|
| `.em` modules, version 4 | Machine code plus relocations in a file | The loader copies it into new executable memory: the same permission is needed |
| `.em` version 5 | IR, turned into machine code on load | Same |
| `ember_bundle` | Appends an `.em` to a ready-made program | Same, and it makes programs, not libraries |
| x64 Win64, x64 SysV and ARM64 emitters | Bytes plus a list of places that hold addresses | **This is what we use** |
| ThinIR interpreter | Runs without executable memory | About 100 us a sample for Howl; a sample lasts 20.8 us |

**Missing:** a step that turns emitted bytes into something a normal linker accepts, and a way for several instances to
share code that was written for one. A script's global variables sit at a fixed address in the code, so two plugin
instances would share one filter memory.

### 3.3 The design: code with no addresses in it

Ember's generated code keeps a pointer to the per-call context in one register (`r14` on x64, `x19` on ARM64). The build
step replaces every baked address by a load from a small table that sits right behind the context:

| Baked today | x64: 10 bytes become | ARM64: one instruction becomes |
|---|---|---|
| Globals, dispatch table, natives | `mov reg, [r14 + n]` and a 3-byte no-op | `ldr xN, [x19, #n]` |
| Trap handler | the same | the same |
| Trap text pointer | zero; the reason code stays | zero |

The result is plain bytes with **no relocations**. They go into an assembler file (`.byte` lines) and are linked into the
plugin's normal code section. No memory is ever made executable. Every plugin instance has its own table and its own
globals, and all instances share the code.

**The probe** (Appendix A) did this for all four filters:

| Check | x64 (native) | ARM64 (qemu) |
|---|---|---|
| Output equals the JIT, 32-bit and 64-bit audio, moving cutoff, mixed block sizes from 1 to 512 | **bit for bit** | **bit for bit** |
| Two instances running in turn do not affect each other | yes | yes |
| A runaway budget stops the script and returns control | yes | yes |
| Two builds of the same script give the same bytes | yes | yes |
| Relocations in the linked code | 0 | not checked |
| Code size per filter | 67 to 80 KB | 45 to 52 KB |

**Any machine can produce the code for every target.** The bytes for Win64, SysV x64 and ARM64 came out identical on
an x64 and an ARM64 host (Howl and Squelch checked, without optimiser passes).

**Not proven yet:** Win64 code *running* this way (CI does it in P0), Apple's linker and a signed bundle (CI in P0), and
string constants, which the menu script needs. Those become a load relative to the instruction pointer, which also fits
in the available bytes.

### 3.4 The generator

`examples/filter_plugin/aot/ember_aot.cpp`, a build tool:

1. Reads `examples/filters/<name>_vst.ember`. Nothing is copied into the plugin's folder.
2. Compiles through the IR backend, with the same options as the JIT.
3. Rewrites the addresses as above, and refuses anything it does not know, with the function's name.
4. **Compiles twice with different base addresses and compares.** Any byte that differs and is not in the list of known
   places is a missed address, and the build fails. This is the guard against later changes in the emitters.
5. Writes the `.S` file, the start values of the globals, the entry points and the `@param` list.

It runs as part of the normal build on each platform. The Intel half of the Mac bundle is produced by the same tool with
the target set to SysV x64, plus a small entry thunk of our own.

### 3.5 No change in `src/`

- The tool only reads the public results of the compiler (`CompiledFn`: bytes and fixups).
- **The trap handler's address is not in the fixup list.** The tool gives the compiler a recognisable marker as the
  handler and finds it. A proper fixup entry would be cleaner. That is a small change in `src/` for after the other job
  lands, and this plan does not need it.
- **Shared files:** the root `CMakeLists.txt` gets one option and one `add_subdirectory` at the end, and
  `vst3_abi.hpp` gets W1, W2 and W8. The other job edits other parts of `CMakeLists.txt` and
  leaves the header alone. `audio_pipeline.*` is not edited here.
- **After that job merges:** take its option set for the generator. One line, then rebuild and compare again.

### 3.6 The JIT, for the player's scripts only

- The same rewriting runs at run time, so a script needs **one** block of executable memory instead of one per function.
  That stays closest to Apple's rule, and plugin instances with the same script can share it.
- **The plugin asks once, when a script is first loaded.** It never tries the older method without `MAP_JIT` on a Mac,
  because a refusal there can kill the process instead of returning an error.
- Someone who never loads a script never causes executable memory to exist.
- **If refused** (or on an Intel Mac): the slot passes sound through unfiltered, its cart shows "THIS HOST DOES NOT ALLOW
  NEW CODE", the source stays readable, and the project keeps the script for a machine that can run it.

## 4. The three hosts

Marks: **D** documented by the maker, **R** reported by users or developers, **B** believed from general experience.
**Nothing in this table can be tested on this machine.** CI covers the calls, not the hosts.

| Topic | Cakewalk / Sonar (Windows) | Cubase (Windows, macOS) | FL Studio (Windows, macOS) |
|---|---|---|---|
| Scan | A separate scanner with an optional sandbox and a log, `%appdata%\Cakewalk\VstScan.log` (R). One bad plugin can hang the whole scan (R) | Plugins that fail an internal test or crash go to a blocklist; there is a button to reactivate them (R) | Scans, then loads again for real. A plugin can pass the scan and still fail to load (R) |
| File form | Older versions do not know folder bundles (R) | Single file or bundle (B) | Both (R) |
| Folder | `C:\Program Files\Common Files\VST3` (D for VST3) | the same; `/Library/Audio/Plug-Ins/VST3` on macOS (D) | the same (B) |
| Formats | VST3 (R) | **VST3 only** since Cubase 15 (R, shop pages) | VST3 (D) |
| Channels | Asks for mono on mono tracks (B) | Also asks for surround; refusing is normal (B) | Always stereo (B) |
| Blocks | Constant, up to the driver's size (B) | Constant, with a second size for tracks that are not monitored (B) | **Sizes vary from call to call** (B). An option forces fixed sizes (D) |
| Call order | | | Before 25.1.6 it activated buses after activating the plugin (R): accept it |
| Silence | | "Suspend VST3 processing" watches the output and the tail (R) | |
| Keys | A button sends all keys to the plugin (B) | Sends keys through the view; unused keys must be refused (D for VST3) | Can keep the keyboard for itself. A plugin that takes the space bar breaks play/stop (R) |
| Scaling | (B) unknown | Tells the plugin the scale factor (B) | A per-plugin "DPI aware" switch (D). Off means Windows stretches the window and it blurs |
| Bridging | | | Can run a plugin in its own process (D). Nothing may be shared between instances through memory |
| Rendering | | | Tells the plugin when it renders (D). We ignore it on purpose (2.5) |

**What the design does about it:**
1. **Scanning is instant and harmless.** Loading the file starts no thread, reads no file and compiles nothing.
2. **Any block size from 0 to the promised maximum works, and larger ones are cut into pieces.** Zero samples means
   "parameters only".
3. **The window may never exist.** Nothing in the sound depends on it.
4. **Keys:** the arrow keys, Enter and Escape are used only while the pointer is over the window. Everything else,
   above all the space bar, is refused so the host gets it.
5. **Odd call orders are accepted:** state before or after activation, buses late, a view opened twice, `removed`
   without `attached`.
6. **State:** the same object is processor and controller, and the header gives both roles one `getState`. Hosts call it
   twice, and both calls must work in either order.

## 5. The window

### 5.1 Drawing

- **A software framebuffer, no OpenGL.** One 8-bit canvas, turned into 32-bit pixels by repeating each pixel, then
  copied to the window. No filtering anywhere, so the pixels are always sharp.
- **The canvas is 320 x 288 fine pixels.** The console screens are drawn at 160 x 144 and doubled. The code page uses the
  fine pixels.

| Fine pixel size | Window | For |
|---|---|---|
| 2 | 640 x 576 | normal screens (default at 100%) |
| 3 | 960 x 864 | 150% |
| 4 | 1280 x 1152 | 200%, and the default on a Retina Mac |

- The size follows the host's scale factor, rounded to a whole number, and can be changed in the window. It never exceeds
  the screen. A scale of 125% gives size 2 with sharp pixels, rather than a blurred in-between size.
- 60 frames a second at most, and fewer when nothing moves.

### 5.2 Platforms

| | Windows | macOS | Linux (our tests) |
|---|---|---|---|
| Parent | `HWND` | `NSView` | `X11EmbedWindowID` |
| Copy | `SetDIBitsToDevice` | `CGImage`, interpolation off | `XPutImage` |
| Clock | `SetTimer` | `NSTimer` | the host's run loop |
| Care | The window class is registered with the plugin's own module handle and a unique name | Class names are made unique at run time: two versions of the plugin in one host would otherwise clash | libX11 only |
| Order | first | third | second |

### 5.3 Threads

| Thread | May | May not |
|---|---|---|
| Audio | read atomics, take a prepared filter, write meters and scope samples into fixed rings | allocate, lock, log, wait, free |
| Window (the host's UI thread) | draw, run the menu script, send edits to the host | wait for audio, compile |
| Worker (started with the first script or the first curve) | compile, read files, measure curves, free old scripts | touch a script that is playing |

Knob moves go to the host (`beginEdit`, `performEdit`, `endEdit`), and the host sends them back into the audio call. An
open edit is always closed, also when the window disappears in the middle of a drag.

### 5.4 Interfaces the header lacks

| Interface | For | When |
|---|---|---|
| `IPlugView` (12 methods), `IPlugFrame`, `ViewRect`, the platform names | any window at all | P2 |
| `IPlugViewContentScaleSupport` | scaling on Windows | P2 |
| Key codes and modifier flags | arrow keys, Shift for fine moves | P2 |
| `IRunLoop`, `ITimerHandler`, `IEventHandler` | Linux | P2 |
| `IComponentHandler3`, `IContextMenu`, `IContextMenuItem`, `IContextMenuTarget` | the host's own right-click menu on a knob | P2 |
| `IParameterFinder` | the host asks which knob is under the mouse | P2 |
| `kIsHidden`, `kIsProgramChange`, `kLatencyChanged` and the other restart flags | correct flags | P0 |

They go into `examples/filter_plugin/vst3_view_abi.hpp`, written from the public interface documentation. **The ids and
the method order are the danger here**, as W1 shows, so every one is checked by an outside program (section 8.3).

## 6. The menu and the code side

### 6.1 An Ember script draws it

**Practical, and shown to work.** `docs/planning/filter_plugin/menu_mock.ember` is a cart. It runs on `console_run`
today. It uses at most 44,000 budget units a frame.

![Mock of the boot, picker, filter and scope screens](filter_plugin/menu_mock.png)

*A mock with made-up numbers, drawn by an Ember script with the console's own font and palette.*

- **The menu script is compiled ahead of time like the filters**, so it works on every host.
- **It does not link the console core.** That core keeps one device for the whole process, and a host can show several
  plugin windows. The plugin has a small screen of its own per window, with the same drawing natives (`cls`, `rect`,
  `line`, `circ`, `spr`, `text` and so on), the console's font file and its palette. A test draws the same scene on both
  and compares every pixel.
- **New natives for the menu:** pointer position and buttons, wheel, Shift; read a parameter, its text and its limits;
  begin, change and end an edit; meters, curve, scope and spectrum data; source lines with colours; preset and script
  lists.
- **If the menu script ever traps,** the window shows "MENU STOPPED, CLICK TO RESTART". The sound goes on.

### 6.2 Boot

- The first time an instance's window opens: the flame grows from a spark, the name appears, about 1.2 seconds.
- Any click or key skips it. The sound is already running, because the window is not involved in it.
- **No boot sound.** A plugin must never add sound of its own to a mix.
- Closing and reopening goes straight to the last page. The boot can be switched off for good.

### 6.3 Carts: the picker

- A grid of carts, like the console's launcher: a 24 x 24 icon on each, an amber frame around the current one.
- Icons: Howl, a head thrown back and calling. Cascade, a four-step waterfall. Prism, a ray that fans out. Squelch, a
  splashing drop. (The mock's icons are drafts.)
- The banner names the filter in one line of plain words:

| Filter | Line |
|---|---|
| Howl | SCREAMS WHEN YOU PUSH IT |
| Cascade | WARM AND HEAVY, THE CLASSIC SWEEP |
| Prism | CLEAN, GLIDES FROM DARK TO BRIGHT |
| Squelch | RUBBERY AND ACID |

- Click: the filter fades in. Double-click: it also opens its page. The player's scripts follow as more carts, and "+"
  makes a new one.

### 6.4 Knobs: a filter's page

From top to bottom: name and preset, response curve with input and output meters, four large knobs (Cutoff, Resonance,
Drive, Level), the filter's own switches and sliders, the second cart, the help line, the page tabs.

| Action | Result |
|---|---|
| Drag up or down | full range in 200 screen pixels |
| Shift and drag | ten times finer |
| Wheel | 2% a notch; with Shift 0.2% |
| Double-click, or Ctrl-click (Cmd-click on macOS) | back to the default |
| Right-click on a control | the host's own menu (automation, MIDI learn), where the host offers one |
| Arrow keys | choose a control and change it, where the host passes keys on |

- **Automation is visible:** a control that the host moves turns with it and gets a small amber mark.
- **The help line** explains the control under the mouse in plain words, at most 39 characters. "CUTOFF: WHERE THE SOUND
  GOES DARK", "RESONANCE: MAKES THE EDGE SING", "DRIVE: PUSHES THE FILTER UNTIL IT BITES".
- **The curve is measured, not drawn from a formula.** A spare copy of the running filter gets a short quiet click on the
  worker thread, and its spectrum is the curve. So it is right for every filter, for later fixes, and for the
  player's scripts. It is redrawn at most 15 times a second, and only after a change.

### 6.5 Presets

The arrows beside the name step through the presets. A click on the name opens the list, sorted by filter, with the player's
presets first. A star marks a preset changed since it was loaded. "SAVE AS" asks for a name where the host passes keys on,
and otherwise picks the next free one ("MINE 07"), which can be renamed as a file.

### 6.6 Scope

A triggered wave of the output, the spectrum with the curve over it, and the cost: percent of real time, for each slot.

### 6.7 Small touches

- The flame in the corner follows the output level and throws sparks when the output clips.
- When the plugin sleeps, the flame burns down to embers. That also shows that it costs nothing now.
- A script that does not compile turns the flame blue until it is fixed.

### 6.8 Code: the source page

```
+-----------------------------------------------------+
| (flame) MY HOWL             LIVE   saved 14:02:11   |
+-----------------------------------------------------+
| 188  @realtime                                      |
| 189  fn fx_tick(ch: i64, x: f64) -> f64 {           |
| 190      let b: i64 = ch * 32;                      |
| 191      let g: f64 = fx_g * 1.02                   |
| 192      return howl_sec(b, x, g, fx_c[2]);         |
+-----------------------------------------------------+
| LINE 192: expected ';'         STILL PLAYING 14:02  |
| [OPEN IN MY EDITOR]  [EDIT A COPY]  [WIDE]          |
+-----------------------------------------------------+
```

- **A new pixel font, 5 x 7 with real small letters.** The console's 3 x 5 font has capitals only, and Ember cares about
  the difference. 53 columns fit, or about 106 with "WIDE", which asks the host for a wider window.
- **Colours from the console palette:** keywords orange, types blue, numbers yellow, `@` lines red, comments grey, the
  rest pale.
- `@param` lines show the knob's current value at the end of the line.
- **The built-in sources are shown without their opening comment.** Those comments name classic hardware, and the product
  must not. The build leaves them out and puts our own header there. A test searches the finished file for the names.

**Decision: in the first version, editing happens in the player's own editor, not in the window.**
- Hosts handle the keyboard differently, and FL Studio can keep it for itself. A half-working text editor is worse than
  none.
- That editor already does everything an editor should.
- An editor in the window is stage P7, after the real hosts have shown what they pass on.

**How it goes:**
1. "EDIT A COPY" writes the built-in filter to the user folder as `my_howl.ember` and opens it in the program the system
   uses for text. "+" does the same with the template: a small, commented one-knob filter.
2. On saving, the worker thread sees the change within a quarter of a second, and waits until two reads agree, so a
   half-written file is never used.
3. It compiles (10 ms for Howl on this machine), tries the script out (6.10), and hands it over.
4. The new version fades in over 20 ms.
5. If it does not compile, the last good version keeps playing and the page shows the message at its line.

**The folder:** `Documents\Cinderbox` on Windows and `~/Music/Cinderbox` on macOS, where Documents would bring up a
permission question in the host's name. It is created only when one of those buttons is pressed.

### 6.9 Own scripts and the fixed parameter list

- **By name first.** `Cutoff`, `Resonance`, `Drive` and `Output` in a script's `@param` lines connect to the shared knobs.
  `Quality` and `Bypass` follow the plugin's. So automation written for Howl keeps working on a copy of Howl.
- **The rest go to Knob 1 to Knob 8**, in the order of their ids. Those eight are always in the host's list.
- The window shows the script's names and units. The host shows "A Knob 1", with the value in the script's units.
- A parameter in Hz with a positive minimum gets a logarithmic knob. Everything else is linear.
- More than eight: the script still loads, the extra ones stay at their defaults, and the page says which.
- Renaming or reordering `@param` lines moves automation, as in any program. The template's comments say so.

### 6.10 Bad and slow scripts

| Danger | Guard |
|---|---|
| Files, locks, allocation, endless recursion | `@realtime` refuses them when compiling. Checked: recursion is refused with its line |
| Reading or writing any memory | These scripts get **no raw memory natives**. The plugin registers safe versions of the audio natives that ignore a wrong context (W6) |
| Array index out of range | Ember's bounds check stops the script. The message names the line |
| Endless loop | The budget: 200,000 units a frame, about four times the heaviest built-in filter |
| Any of these on the audio thread | **A trial first:** the worker runs each new version on a tenth of a second of noise and silence with extreme settings. What traps, blows up or is far too slow never reaches the audio thread |
| Too slow for real time | Over 60% of real time for a second: a warning. Over 100% for half a second: the slot goes to pass-through and says why |
| Not-a-number, or a huge output | Replaced by zero and the filter restarts; the slot's output is limited to +12 dBFS |
| Deep stacks | Depth limit 32, and the total frame size is checked when compiling |
| A trap | Returns to the plugin. The slot fades to the last good version, or to pass-through. `abort()` is never called, and the memory failsafe is off (W7) |

### 6.11 A project whose script file has gone

The full source is saved inside the project (up to 256 KB a script).

| When the project opens | What plays | What the page says |
|---|---|---|
| The file is there and equal | the file, and it is watched | nothing |
| The file has changed since | **the project's version** | "FILE HAS CHANGED: USE IT / KEEP THIS" |
| The file is gone | the project's version | "FILE NOT FOUND: SAVE A COPY" |
| New code is not allowed here | sound passes through | "THIS HOST DOES NOT ALLOW NEW CODE" |

## 7. Packages

### 7.1 Windows

- **A zip** with `Cinderbox.vst3` and `READ ME.txt`. Install: copy the one file to
  `C:\Program Files\Common Files\VST3` and confirm Windows' question.
- **An installer later** (stage P6). NSIS is available in MSYS2, so CI can build it.
  - The per-user folder (`%LOCALAPPDATA%\Programs\Common\VST3`) is in Steinberg's documentation, "mainly for development".
    Whether these three hosts look there is not documented, so the common folder is the default.
  - An unsigned installer meets a "Windows protected your PC" page. An unsigned plugin file does not.
- **Smart App Control is a real obstacle.** Windows 11 can block unsigned plugin files outright, with no exception for one
  file, and Steinberg's forum has reports of it. It is off on many machines. **Look first:** Windows Security, App &
  browser control, Smart App Control settings. If it is on, the plugin must be signed. Telling anyone to switch it off is
  not our answer.

### 7.2 macOS

- **A universal bundle:** an Apple Silicon half with everything, and an Intel half with the built-in filters only (no JIT
  there). Two builds joined with `lipo`, because the repo's checks assume one architecture at a time.
- **Signed ad hoc** (`codesign -s -`), which Apple Silicon needs to load it at all.
- **Built on the same Mac:** it just works, because it was never downloaded.
- **Downloaded on another Mac:** macOS says it cannot check the developer. "Open Anyway" often does not appear for plugins
  (R). The reliable way is one Terminal line, in the instructions:

  ```
  xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/VST3/Cinderbox.vst3
  ```

- Without that line only a paid Apple Developer ID and notarisation help.
- **`tools/build_filter_plugin_mac.sh`:** checks for the command line tools and CMake, builds both halves, joins and
  signs them, runs the tests, and copies the bundle to `~/Library/Audio/Plug-Ins/VST3`. One command.

### 7.3 Instructions (in the package, one short page)

| Host | Steps |
|---|---|
| Cakewalk / Sonar | Copy the file. Preferences, VST Settings, Scan. It is under Audio FX. If it is missing, turn on the scan log and look in `VstScan.log` |
| Cubase | Copy the file. Start Cubase. It is under Filter in the insert list. If it is missing: Studio, VST Plug-in Manager, Blocklist, Reactivate |
| FL Studio | Copy the file. Options, Manage plugins, Find more plugins. Add it on a mixer track. If the window is blurred, turn on "DPI aware" in the plugin's settings |

The menu names come from memory and vendor pages. Whoever tests each host corrects them.

### 7.4 CI

`.github/workflows/filter-plugin.yml`, on pushes to `feat/filter-plugin` and by hand:

| Job | Does |
|---|---|
| `windows` (MSYS2 MinGW) | build, tests, import list, name search, Steinberg's validator and pluginval, zip |
| `macos` (macos-15) | both halves, tests on the Apple Silicon half, validators, bundle |
| `linux` | tests, sanitizers, screen images, all three targets' code hashes |

Steinberg's validator is built on the runner from the repo's existing SDK submodule, and pluginval is downloaded there.
Both only *test* our file. Nothing of theirs is linked or shipped, and neither is needed on this machine.

## 8. Tests

### 8.1 Rules

Every test has a control that must fail. Gates use exact results. Times are printed, except the speed gate, which is
measured by hand on a quiet machine.

### 8.2 Ours

| Test | Checks | Control that must fail |
|---|---|---|
| `fp_aot_equal` | built-in code equals the JIT bit for bit: four filters, both qualities, both sample types | one changed constant in a script copy |
| `fp_aot_addresses` | two base addresses, no unknown difference; no relocations | an emitter address that is left out of the list |
| `fp_instances` | 16 instances on 4 threads equal 16 alone | a shared globals block |
| `fp_params` | the list equals a committed file, and old lines never change | swap two ids; change a step count |
| `fp_blocks` | any split of the input gives the same output: 1 to 4,096, zero, random sizes, more than the maximum | drop the change offsets |
| `fp_switch` | no click when changing filter, bypass, slot or script: no step above the signal's own | fade length 0 |
| `fp_silence` | a self-oscillating filter keeps sounding over silent input, and its output is not flagged silent; a quiet one sleeps | the old rule (W3) |
| `fp_latency` | dry and wet line up to the sample in every quality; the number never changes | leave out the padding |
| `fp_state` | save, load, save gives the same bytes; unknown chunks survive; 10,000 damaged states neither crash nor hang | a length that is not checked |
| `fp_no_alloc` | nothing is allocated or locked during `process`, also while switching, reloading and with the window open | one `new` |
| `fp_reload` | good, broken, good again: the sound never stops, the error has its line | hand over without compiling |
| `fp_badscripts` | 30 hostile scripts: raw memory, endless loops, recursion, index errors, not-a-number, 1,000 saves in a row | switch off one guard for each group |
| `fp_no_jit` | with executable memory refused: the built-ins are unchanged, scripts pass sound through, projects keep them | a build that runs the built-ins on the JIT |
| `fp_screen_same` | our screen equals the console's, pixel for pixel | one changed font row |
| `fp_pages` | every page as an image with a known hash, and no text runs over its box | a label that is too long |
| `fp_view` | open, close, reopen 200 times; two windows; closed during a drag; never opened | forget one `endEdit` |
| `fp_names` | no classic brand name in the file, menu or presets | add one |
| `filter_lab` specs | run on the ahead-of-time code as well as the JIT | the existing mutants |

**Real windows:** pages are rendered without a window. Win32 runs on the Windows runner. X11 runs on a virtual display in
CI, since this machine has none installed. A real window here is opened only for a last look, briefly.

### 8.3 Other people's checkers

Steinberg's `validator` and Tracktion's `pluginval` run on the finished Windows and macOS files. W1 and W2 are the reason:
a wrong constant in our header is wrong in our tests too. **Control:** a build with `kIsBypass` set back to `1 << 15`
should be caught. If neither tool notices, a direct check of the raw flag value is added.

### 8.4 By hand, in real hosts

One page of about 20 steps for each host: scan, load, sound, automate Cutoff, switch filters while playing, save, close,
reopen, render, window at 100% and 150%, space bar, right-click, two instances, edit a script. The user runs it in FL
Studio before release. Cubase and Cakewalk need a trial or a free edition.

## 9. Stages

Each stage is a few commits and is reviewed before the next.

| Stage | Content | Done when |
|---|---|---|
| **P0** | Header fixes, the generator, the entry thunk, a plugin that loads, the CI workflow | The four filters run ahead-of-time compiled on Windows, macOS and Linux runners, equal to the JIT. The validators load the file |
| **P1** | Engine: two slots, parameters, switching, latency, silence, state, presets | The tests of 8.2 without a window pass. A Windows zip works in a real host with the host's own sliders |
| **P2** | Window on X11 and Win32, the menu script, the carts, knobs, presets and scope pages | Page images approved by the user. The view tests pass on the Windows runner |
| **P3** | The code page: source view, user folder, hot reload, template, own scripts as carts, the guards | `fp_reload`, `fp_badscripts` and `fp_no_jit` pass |
| **P4** | Windows package, instructions, the speed gate, the hand test in FL Studio | **Version 1.0 for Windows** |
| **P5** | macOS: Cocoa window, universal bundle, build script | The user's Mac builds and runs it |
| **P6** | The second slot's page, the installer, signing if wanted | |
| **P7** | Later: an editor in the window; "build my script into a plugin of its own"; the menu script open to changes | |

**The smallest version worth releasing:** P0 to P4. That is Windows, four filters, the console menu, presets, and own
scripts with hot reload. If a date forces a cut, P3 shrinks to a page that shows the source without running new code.
Everything else in that version stays.

**Order with the other jobs:** the filter fixes and the faster JIT come in by merging. P4 waits for the speed work, and
P0 to P3 do not.

## 10. Risks

| Risk | Answer |
|---|---|
| The filters stay too slow | The gate and its fallback (2.7) |
| A wrong constant or method order in our header | Outside checkers in P0, before anything is built on it |
| Smart App Control on the target machine | Look first; sign if needed (7.1) |
| Cubase and Cakewalk behave differently from the documentation | The hand test. A diagnostic log that is off by default and records the host's calls |
| A Mac host refuses the JIT | Only the player's scripts are affected (3.6) |
| Ember changes and the generator misses an address | The two-address comparison fails the build |
| `tan`, `exp` and `log` differ in the last bit between Windows, macOS and Linux | Inaudible. The other job moves them into Ember |
| ARM64 loads reach 32,760 bytes past the context, and the context is already 22,176 bytes | A compile-time check in the generator |

## 11. Decisions for the user

| # | Question | Default |
|---|---|---|
| D1 | The name | **Cinderbox** (or Ember Hearth, Filter Carts) |
| D2 | Is there a date it must be ready for? | **No date.** With one, the cut in section 9 |
| D3 | First version: scripts are edited in the player's own editor, not in the window | **Yes** |
| D4 | Release only when each filter is under 8% of a core in stereo, or fall back to Eco | **Yes** |
| D5 | Code signing: Windows needs a certificate, macOS a paid Apple account | **Unsigned**, after a look at Smart App Control on the target PC |
| D6 | Who tests in Cubase and Cakewalk before release? | **The user tests FL Studio** and, on the Mac, a Cubase trial. Cakewalk stays untested until someone has it |
| D7 | Two filters in series: in the list from the start, on screen in P6 | **Yes** |

**One thing only a Mac can answer:** the two `codesign` lines in 3.1.

## 12. Sources

Read on 2026-12-22.

- Apple: [allow-jit entitlement](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.cs.allow-jit),
  [Porting just-in-time compilers to Apple silicon](https://developer.apple.com/documentation/apple-silicon/porting-just-in-time-compilers-to-apple-silicon)
- Steinberg: [plug-in locations](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical+Documentation/Locations+Format/Plugin+Locations.html),
  [plug-in format](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical+Documentation/Locations+Format/Plugin+Format.html),
  [processing FAQ](https://steinbergmedia.github.io/vst3_dev_portal/pages/FAQ/Processing.html),
  [IPlugView](https://steinbergmedia.github.io/vst3_doc/base/classSteinberg_1_1IPlugView.html),
  [ParameterInfo](https://steinbergmedia.github.io/vst3_doc/vstinterfaces/structSteinberg_1_1Vst_1_1ParameterInfo.html),
  [content scaling](https://steinbergmedia.github.io/vst3_dev_portal/pages/Technical+Documentation/Change+History/3.6.6/IPlugViewContentScaleSupport.html),
  [Cubase 15 systems](https://o.steinberg.net/en/support/downloads/cubase_15.html)
- Steinberg's forum: [Smart App Control and unsigned plug-ins](https://forums.steinberg.net/t/windows-11-smart-app-control-blocks-unsigned-vst-3-plug-ins-please-sign-all-your-windows-binaries/1047801),
  [suspend VST3 processing](https://forums.steinberg.net/t/suspend-vst-3-plug-in-processing-cannot-be-disabled/809445),
  [blocklist](https://forums.steinberg.net/t/cubase-13-and-diva-vst3-blocklist/906460)
- Image-Line: [plugin wrapper manual](https://www.image-line.com/fl-studio-learning/fl-studio-online-manual/html/plugins/wrapper.htm)
- JUCE forum: [hosting under the hardened runtime](https://forum.juce.com/t/vst-plugin-hosting-not-working-with-hardened-runtime/65463),
  [Studio One's entitlements](https://forum.juce.com/t/apple-gatekeeper-notarised-distributables/29952?page=4),
  [FL Studio's call order](https://forum.juce.com/t/fl-studio-misbehaving/67171),
  [the space bar in FL Studio](https://forum.juce.com/t/vst3-plugin-in-fl-studio-2021-spacebar-not-being-passed-onto-daw/55214)
- Cakewalk's forum: [scan log and sandbox](https://discuss.cakewalk.com/topic/90093-vst-scan-stuck-on-waves-plugins-solved/),
  [folder bundles in old versions](https://discuss.cakewalk.com/topic/79994-several-new-instrument-and-plugin-updates-no-longer-work-as-vst3s/page/2/)
- [Reaktor 6.5 with Apple Silicon and VST3](https://www.kvraudio.com/news/native-instruments-updates-kontakt-to-v7-3-0-and-reaktor-to-v6-5-0-incl-apple-silicon-and-vst3-57626),
  [Plug'n Script](https://www.bluecataudio.com/Products/Product_PlugNScript/)

## Appendix A. The probes

The sources are in `docs/planning/filter_plugin/probe/`. They are throwaway code, kept as the starting point for P0.

- `aot_gen.cpp`: compiles a script with the wrapper's own path, replaces the addresses, writes `<name>.S` and
  `<name>.inc`.
- `aot_run.cpp`: links the result and compares it with the JIT, checks two instances and the budget trap.
- `aot_cross.cpp`: hashes the code for Win64, SysV and ARM64 made on one host.

```
# in a build with EMBER_BUILD_VST3=ON; LIBS = libember_vst3_processor.a libember_ext_audio.a libember_ext_math.a
#   libember.a libember_frontend.a libember.a libember_frontend.a libember_ed25519.a -lpthread
# INC = -Isrc -Iexamples/vst3_wrapper -Iextensions/audio -Iextensions/math
g++ -std=c++17 -O2 $INC aot_gen.cpp $LIBS -o gen
./gen examples/filters/howl_vst.ember howl howl
g++ -std=c++17 -O2 $INC -DINC='"howl.inc"' -DCODE=howl_code aot_run.cpp howl.S $LIBS -o run
./run examples/filters/howl_vst.ember 200000
```

For ARM64 the same with `aarch64-linux-gnu-g++ -static` and `qemu-aarch64`.

Results on x64, 200,000 stereo frames, Resonance 0.9, Drive 0.6 (qemu: 20,000 frames, the same "yes" in every column):

| Filter | Functions | Addresses replaced (bases, natives, traps) | Equal, f32 | Equal, f64 | Instances independent | Trap contained |
|---|---|---|---|---|---|---|
| Howl | 20 | 191, 51, 188 | yes | yes | yes | yes |
| Cascade | 19 | 209, 51, 205 | yes | yes | yes | yes |
| Prism | 19 | 177, 51, 185 | yes | yes | yes | yes |
| Squelch | 20 | 229, 51, 207 | yes | yes | yes | yes |

Compiling Howl with the JIT took 10 to 26 ms. Error messages carry the line ("unexpected token ';' @ line 3").

## Addendum from the main session (2026-12-22): a second plugin will share this one's shell. Binding for the window stage

The user has approved a sibling plugin: an instrument that holds the console's music generator (its own plugin, not a tab here; same look, same code
side, shipped in the same download). It is queued to start once this plugin's window works. So build the shared parts to be used twice, without
building any of the second plugin now:
- The window, the framebuffer interface, the mouse and keyboard handling, the pixel controls, the preset browser, the code screen with hot reload, the
  parameter and state code, the test host, the CI workflow and the packaging go in shared files that take the plugin's own screens, parameters and
  scripts as input. The filter plugin is one user of them.
- The code must allow for an instrument later: no audio input, note events in and out (the wrapper's ABI header already has IEventList), and the
  music program's tempo and play position (ProcessContext).
- One package can hold both plugins. Decide in the build whether that is two .vst3 bundles or one bundle with two entries, by what Cakewalk, Cubase and
  FL Studio are documented to handle, and note the reason here.

## Addendum 2 from the main session (2026-12-22): a safety limiter on the output. Binding for the window stage

The user: "make sure we have a safety limiter on the output in case of glitches. This should be a configurable, of course."
- **Where:** the last thing in the chain, after the filters, the mix and the output gain, so nothing gets past it: a filter that howls, a user's own script that
  blows up, a preset or filter change. It is the plugin's own code, not part of any Ember script, so a broken script cannot take it down.
- **What:** a look-ahead peak limiter that does nothing audible below its ceiling (bit-identical when it is not acting, apart from its latency), stereo-linked,
  with its latency reported to the music program. Decide on true-peak detection by its cost. Behind it, a hard stop for what is not music: non-finite samples
  become silence, constant DC is removed, and a full-level signal that stays far over the ceiling (a runaway) fades to silence, says so in the window, and
  comes back by itself once the signal is sane or when the user clicks. Never a click or a burst while it acts.
- **Controls:** on/off (on by default), ceiling (default -1 dBFS) and release, as normal automatable parameters saved with the project. The non-finite guard stays
  on even when the limiter is off; say so in the help line. A small gain-reduction light by the output meter, and a clear "SAFETY" mark when the hard stop acts.
- **Turning it off** must also remove its latency, or keep it constant: choose what the three hosts handle best and note why.
- **Tests, with controls:** NaN, infinity, 1e30, a full-scale square burst, sudden +40 dB, a runaway filter and a user script that returns garbage, at every block size,
  mono and stereo: the output never exceeds the ceiling and never clicks. A quiet mix passes unchanged. The tests fail when the limiter is bypassed.
- **It belongs to the shared shell,** so the music generator plugin gets the same one.

## Build status (2026-12-22, branch `feat/filter-plugin`): P0 and P1 done, P2 as a test screen

**Built and in CI.** The plugin is `Cinderbox` (decision D1 default; vendor "Ember", class id fixed in `filter_plugin.cpp`). Files:

| Place | What |
|---|---|
| `examples/filter_plugin/aot/` | the generator `ember_aot`, the instance runner, the four generated tables (3.4) |
| `examples/filter_plugin/` | `filter_params`, `filter_engine`, `filter_state`, `filter_screen`, `filter_plugin` (component and factory) |
| `examples/plugin_shell/` | the shared shell: `shell_params.hpp` (parameter list, curves, text), `shell_canvas` (320x288 8-bit canvas, console palette and font), `shell_view` plus one backend per system (`_win32`, `_cocoa`, `_x11`), `safety_limiter.hpp`, `vst3_view_abi.hpp` (IPlugView and friends) |
| `examples/plugin_shell/host/` | the test host `plugin_host` (shared core, one platform file per system) |
| `.github/workflows/filter-plugin.yml` | Windows x64, macOS arm64, macOS Intel (advisory), Linux, and Linux under ASan+UBSan and TSan |

The filter plugin is one user of the shell; the second plugin (instrument) will bring its own screen, parameter list and engine. The shell knows no
filter. What the instrument still needs and the shell does not yet have: an event bus in `Plugin` (no audio input, `IEventList`), and the music
program's tempo and play position from `ProcessContext` (the header carries the fields since W8).

**One package, two plugins: two `.vst3` bundles, not one bundle with two entries.** Reason: an enabled or blocked plugin is a per-file switch in the
three hosts' plugin managers (Cakewalk's scan results and Cubase's blocklist list files; FL Studio lists files), a crash while loading one file then
cannot take the other with it, and each plugin has its own state and its own window code. This is a judgement from how the three programs present
plugins, not something tested: neither host is installed here, and the hand test in 8.4 must confirm that both files show up. On Windows and macOS each is a bundle folder (`Cinderbox.vst3\Contents\x86_64-win\Cinderbox.vst3`; the single-file form is the legacy one, and Steinberg's
validator reports it as an invalid bundle structure).

**Header fixes (W1, W2, W8) are in `vst3_abi.hpp`** and nothing else changed: `kIsBypass` is `1 << 16`, `kIsProgramChange` `1 << 15`, `kIsHidden` `1 << 4`; the
Windows `tresult` values are the HRESULTs; `ProcessContext` has the chord, SMPTE sub-frame offset and frame-rate fields. The values were written from memory
of the public interface description, no file of Steinberg's SDK or of VSTGUI was copied; the outside checks (Steinberg's validator, pluginval) run in CI
and their logs are uploaded.

**Parameter list: 54, ids fixed.** Global 1 Bypass, 2 Input, 3 Output, 4 Mix, 5 Quality, 6 Limiter, 7 Ceiling, 8 Release; slot A 1000 + n, slot B 2000 + n
with n = 0 Filter, 1 Cutoff, 2 Resonance, 3 Drive, 4 Level, 100 to 103 Howl (Mode, Character, HP Cutoff, HP Peak), 200 and 201 Cascade (Mode, Comp), 300 and
301 Prism (Mode, Morph), 401 and 402 Squelch (Comp, Thin), 900 to 907 Knob 1 to 8. The committed golden list is `examples/filter_plugin/params.golden`; the host fails
when a line of it is changed or missing.

**Safety stage (addendum 2), built.** `shell/safety_limiter.hpp`, the last thing in the chain. A guard that turns non-finite samples into silence (always on);
a look-ahead peak limiter (65-sample window, 64 samples of latency, stereo-linked, linear release, sample peak: a -1 dBFS ceiling leaves the room an
inter-sample peak needs and oversampled detection would cost more than it gives); a DC servo that takes out a constant offset after 0.3 s; a runaway guard
(more than 12 dB over the ceiling for 0.4 s fades the output to silence over 50 ms, and it returns after 1 s of sane input or when the user clicks the SAFETY
mark). Parameters 6 to 8. **Latency is constant at 134 samples** (70 of the filters, 64 of the stage) with the limiter on or off: a latency that changes at run
time needs a restart request that the three hosts handle in different ways, so it is kept fixed. In bypass the limiter and the servo rest (bypass stays
transparent) and the guard stays on. Not built: a user script that returns garbage (own scripts are P3); the same stage follows them.

**What the host tests pin** (`plugin_host`, 118 checks on Linux): scan, parameter validity, golden list, mono and stereo, 32 and 64 bit, 22.05 to 192 kHz, block
sizes 1 to 4096, split invariance (any cut gives the same bytes), switching without a step (with a control that must fire), constant latency and exact delay
at Mix 0 and bypass, silence rules, state round trip, unknown chunks, damaged states, bit-identity of each filter through the plugin against the script on the JIT
(shifted by the latency), concurrency, leaks, the view (size, scale, resize, mouse, keys, drag closed mid-edit, reopen 200 times, two windows, a view that
outlives its plugin, live-object counts) and the safety stage with controls.

**Findings.**
1. Windows (MSYS2 MinGW) and macOS arm64 run the generated code bit-identical to the JIT (`fp_aot_equal`); code sizes differ by system, so the hashes differ by
   processor type and compiler path and are printed per run, not compared across.
2. Intel macOS cannot link `libember` on this branch: the engine's x86-64 entry thunks exist only for Linux and Windows ("symbol(s) not found for architecture
   x86_64", `ember_keyed_*_thunk`). The job is advisory. A plugin-own thunk would not help while `engine.cpp` still wants those symbols; this needs a `src/` change.
3. macOS Cocoa: `NSTrackingArea` retains its owner, so the first version of the view leaked every closed editor; fixed by removing the areas on detach.
   macOS frees closed window objects late, so the byte-count check is informational there and the exact object counts (live views and native windows) decide.
4. Windows: `WM_MOUSELEAVE` arrives at once when a test sends a move without the real pointer there; the key-over-the-window rule is correct, the test sends the move
   last.

**Outside checks, result (CI run 51126626896, merged with the final filters from master).**
Steinberg's validator (built from the SDK submodule on the runner, it only tests our file): 47 passed, 0 failed on Linux and on Windows. Its first run found two real defects,
both fixed: `IProcessContextRequirements` was missing (mandatory since VST3 3.7) and the single-file Windows form is reported as "invalid bundle structure", so Windows now
ships the bundle folder `Cinderbox.vst3\Contents\x86_64-win\Cinderbox.vst3`; it also tried sample rates of 1234 Hz and 1.2 MHz, which were refused, and every rate from 100 Hz to
100 MHz is now accepted. pluginval at strictness 5 (downloaded on the runner): SUCCESS on Windows and macOS arm64. The IIDs written from memory (IPlugView, IPlugFrame,
IProcessContextRequirements, content scale) are therefore confirmed by two independent hosts. Output of each filter through the plugin, limiter off, is bit-identical to the
script on the JIT on each system, and the eight output hashes (four filters, Eco and Good) are the same on Linux x64, Windows x64 and macOS arm64, and under wine for the Windows build.

## Build status 2 (2026-12-22, branch `feat/filter-plugin`): the window and the player's own scripts

**What exists now.** The window (320x288 fine pixels at 2x, 3x or 4x, the console palette, the 5x7 pixel font in `shell_font57.cpp`) has a flame boot, and three pages.
CARTS is a 3x2 grid (Howl, Cascade, Prism, Squelch, MY SCRIPT, EMPTY) with a banner for the one under the pointer. SOUND has the slot tabs A and B, a line
`IN > A > B > OUT` with the slot lit, the response curve, four knobs (Cutoff, Reso, Drive, Level), each filter's own controls (mode segments and sliders),
MIX, OUT, QUALITY, LIMITER and BYPASS. CODE shows the filter's source with colours and line numbers, and the player's script with its state. A preset box in the
title bar opens the browser: 26 factory sounds in six groups, the player's own (SAVE AS, text files), and Page Up and Page Down step through them.
Controls: drag, Shift for ten times finer, the wheel, double click or Ctrl/Command click to reset, arrow keys, Home, Enter, Escape, Page Up and Down; every
control is also a host parameter and the host's own moves show as an amber mark on the knob for a second.

**Deviations from this plan, on purpose.** (1) 6.1: the menu is C++ drawing behind the shell's `Screen` interface, not an Ember script compiled ahead of time. String constants in ahead-of-time
code were unproven, the code page needed none of it, and the Ember-script menu would have added a second code path to every host without helping the player. What
Ember does show is every filter's source. (2) 6.6: no scope page. (3) The curve is measured, not drawn from a formula: a quiet click (0.001) goes through a spare copy of the
filter and the spectrum of the answer is the curve (the UI thread, about 66 ms apart at most, only while a knob moves), so it is also right for every later fix to the scripts and for
the player's own scripts. `fp_curve` compares it with the lab's circuit models at 50 settings: the largest difference is 0.01 dB. (4) The window does not ask the host for
a right-click menu (needs `IComponentHandler3`); not built.

**Idle cost.** The shell asks the screen `animating()` on each tick and draws only when it says so. `animating()` is true for a change of a parameter value, a meter step (24 steps), the
flame (about 14 frames a second, and only while sound passes), the automation mark, a toast, a curve being measured, or a script state change; otherwise nothing is drawn.
`fp_ui` checks 20000 idle ticks at 60 Hz: no frames, 2 ms of processor time; with sound on the meter the same loop draws.

**Own scripts (P3), built.** `script_host.{hpp,cpp}`. A slot set to MY SCRIPT (filter position 63) plays an Ember file the player writes. The JIT is used here and nowhere else. A worker
thread polls the file (every 100 ms; the file must read the same twice), compiles it (`EmberModule::compileSource`), and tries it out before it can be heard: noise, silence, each parameter at both ends,
a loud square at full settings, under a budget. The trial refuses a script that does not compile (the line number is shown), traps (index out of range, divide by zero), runs too long (the budget stops
an endless loop), returns a value that is not a number, costs more than 150,000 budget units a sample, or reports more than 35 samples of latency. Only then is a second, fresh copy published through
an atomic pointer. The audio thread takes it at the start of a chunk, warms it up for 5 ms and crossfades 20 ms (the same machinery as a filter change), runs it under a budget of 300,000 units a sample, copies its output
through a clamp of plus and minus 4 and a not-a-number check, and hands the old copy back through a ring the worker empties. The audio thread never allocates, locks or frees. A script that fails later is switched off
(the slot passes the sound; the page says STOPPED and why), and the safety stage is behind every script. **Budget units**: about 25 for a pass of a small loop, about 16 a nanosecond today; Howl costs 17,000 to 88,000 a sample
in the JIT. The limit is stated in units so that the test is exact on every machine. Parameters of a script: the names Cutoff, Resonance (percent over 100), Drive (percent over 100) and Output are tied to the slot's four knobs, Quality and Bypass
to those controls, every other `@param` goes to Knob 1 to 8 in the order written (a knob not declared shows NOT USED); a script from a file starts with its knobs at its own defaults.
**Files.** The folder is `Documents\Cinderbox` on Windows and `~/Music/Cinderbox` elsewhere. EDIT A COPY writes `my_<filter>.ember` (the shown source of a built-in: our two-line header, then the filter from its shared helpers on, with maker names taken out of
comments; the generator fails the build if one remains in code), opens it in the player's editor (`ShellExecute`, `open` or `xdg-open`), and points the slot at it. + NEW writes a small low-pass template. The project keeps the script's text
(state chunk SCRP, up to 256 KB a slot) so a project opens on another computer: a deleted file plays the project's copy and says MISSING, a changed file is reported CHANGED with USE THE FILE and KEEP THIS ONE.

**What the host tests pin now** (`plugin_host`, 196 checks without the scripts, 70 in `--scripts-only`): everything from before, the window's size and clicks on the new layout, an idle window drawing nothing, and `testScripts`: a good file goes live, a saved change replaces
it with no step in the sound, a mistake is refused with its line and the last good version plays on, an endless loop and a too-slow script are refused (and a light loop of the same shape is accepted: controls), an index out of range, a not-a-number output, a late not-a-number
(stopped by the engine, the limiter's ceiling holds), a deleted file, a project loaded without its file, a changed file, EDIT A COPY of Howl compiles as a script and plays like the built-in, no maker name in the copy, no thread outlives the plugin.
`fp_ui` (62 checks): the screens driven without a window; `fp_curve` (14); `fp_presets` (25: 26 sounds, none louder than 6 dB over the input, none unstable, all different by at least 1.5 dB, the user's file round trip).

**Not done.** The right-click menu; the scope page; the macOS hardened-runtime result for own scripts (the plugin shows BLOCKED and passes the sound if the host refuses code generation; the CI step reports it); the hand tests in the three programs; the speed gate;
Intel macOS; the filters' Prism fix (`feat/filter-lab`) and the JIT speed work (`feat/wasm-backend`) merge in without changes here because the plugin reads `examples/filters/` and the generator runs on every build.

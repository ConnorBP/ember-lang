# Writing VST Plugins in ember

This guide covers how to write VST3 audio plugins using ember as the DSP scripting language.

## Quick Start

### Build the VST3 wrapper

```bash
cd ember
mkdir buildt && cd buildt
cmake -G Ninja -DCMAKE_CXX_COMPILER=/c/msys64/mingw64/bin/g++.exe ..
cmake --build . -j 8
```

The VST3 plugin is built at `buildt/VST3/Release/ember_gain.vst3/`.

### Load in a DAW

Copy the `.vst3` bundle to your DAW's VST3 plugin directory:
- **Windows**: `C:/Program Files/Common Files/VST3/`
- The DAW will scan and find "ember_gain" in its plugin browser

### Write your own plugin

Create a `.ember` file with a `@realtime` `process_f32` function:

```ember
@realtime
fn process_f32(ctx: i64, frames: i64) -> void {
    let channels: i64 = audio_get_num_input_channels(ctx);
    let mut i: i64 = 0;
    while (i < frames) {
        let mut ch: i64 = 0;
        while (ch < channels) {
            let s: f32 = audio_load_sample(ctx, ch, i);
            audio_store_sample(ctx, ch, i, s * 0.5);  // gain = 0.5
            ch = ch + 1;
        }
        i = i + 1;
    }
}
```

## The ember VST API

### AudioContext

The `ctx: i64` parameter is a pointer to an AudioContext struct containing all audio data. Access it via natives:

| Native | Returns | Description |
|--------|---------|-------------|
| `audio_get_sample_rate(ctx)` | `i64` | Sample rate (e.g., 48000) |
| `audio_get_block_size(ctx)` | `i64` | Max block size |
| `audio_get_num_input_channels(ctx)` | `i64` | Input channel count |
| `audio_get_num_output_channels(ctx)` | `i64` | Output channel count |
| `audio_load_sample(ctx, ch, i)` | `f32` | Load input sample (channel ch, index i) |
| `audio_store_sample(ctx, ch, i, val)` | `void` | Store output sample |
| `audio_load_sample_f64(ctx, ch, i)` | `f64` | Load f64 input sample |
| `audio_store_sample_f64(ctx, ch, i, val)` | `void` | Store f64 output sample |
| `audio_get_parameter(ctx, id)` | `f32` | Get current parameter value |
| `audio_is_playing(ctx)` | `i64` | Transport playing (1/0) |
| `audio_get_bpm(ctx)` | `f64` | Tempo (BPM) |
| `audio_get_ppq(ctx)` | `f64` | Musical position (PPQ) |

### Parameter Automation

Sample-accurate parameter changes are available via:

| Native | Returns | Description |
|--------|---------|-------------|
| `audio_get_param_change_count(ctx)` | `i64` | Number of parameter changes in this block |
| `audio_get_param_change_id(ctx, i)` | `i64` | Parameter ID for change i |
| `audio_get_param_change_offset(ctx, i)` | `i64` | Sample offset for change i |
| `audio_get_param_change_value(ctx, i)` | `f32` | New value for change i |

### MIDI Events

| Native | Returns | Description |
|--------|---------|-------------|
| `audio_get_event_count(ctx)` | `i64` | Number of MIDI events in this block |
| `audio_get_event_type(ctx, i)` | `i64` | Event type (0=NoteOn, 1=NoteOff) |
| `audio_get_event_channel(ctx, i)` | `i64` | MIDI channel |
| `audio_get_event_note(ctx, i)` | `i64` | Note number (0-127) |
| `audio_get_event_velocity(ctx, i)` | `i64` | Velocity (0-127) |
| `audio_get_event_offset(ctx, i)` | `i64` | Sample offset |
| `audio_add_event(ctx, type, ch, note, vel, offset)` | `void` | Output a MIDI event |

### Latency, Tail, State

```ember
fn get_latency() -> i64 { return 0; }  // report latency in samples
fn get_tail() -> i64 { return 0; }     // report tail length in samples
fn save_state() -> i64 { ... }         // save DSP state, return handle
fn load_state(state: i64) -> void { ... }  // restore DSP state
```

### @realtime Annotation

The `@realtime` annotation tells the ember compiler to validate that your function is real-time safe. The following are **forbidden** in `@realtime` functions:

- GC allocation (`gc_alloc`, `new`, `delete`)
- I/O operations (`print`, `file_*`, `path_*`)
- Thread operations (`thread_create`, `mutex_*`)
- Exceptions (`try`/`catch`/`throw`)
- FFI (`call_raw`, `make_executable`)

## Example Plugins

| Plugin | File | Description |
|--------|------|-------------|
| Gain | `gain_vst.ember` | Simple gain effect with parameter automation |
| Delay | `delay_vst.ember` | Delay with feedback and mix controls |
| Filter | `filter_vst.ember` | Biquad lowpass filter with cutoff/resonance |
| Howl | `examples/filters/howl_vst.ember` | MS-20-style filters (Classic and Late characters, LP, 6 dB/oct HP, series), self-oscillating resonance, drive; 2x oversampling |
| Cascade | `examples/filters/cascade_vst.ember` | Transistor-ladder filter (LP24, LP12, BP12, HP24), self-oscillating resonance, drive |
| Prism | `examples/filters/prism_vst.ember` | State-variable filter with an LP/notch/HP morph and band-pass; no self-oscillation |
| Squelch | `examples/filters/squelch_vst.ember` | Diode-ladder (TB-303-style) low-pass with squelchy resonance; see `docs/FILTER_LAB.md` |
| Oscillator | `oscillator_vst.ember` | MIDI instrument with sine/square/saw waveforms |
| Synth | `synth_vst.ember` | Simple synthesizer with ADSR envelope |

## Hot Reload

The VST3 wrapper supports **hot reload** — edit your `.ember` DSP script while the plugin runs in the DAW:

1. The wrapper watches the `.ember` file for changes
2. On change, it recompiles the script on a background thread
3. The new module is swapped atomically at the next block boundary
4. Old JIT pages are reclaimed safely (no audio glitches)
5. DSP state is preserved via `save_state`/`load_state`

**Failure retention**: if the new script fails to compile, the last known-good processor continues running.

## Testing

### Headless DSP Harness

```bash
# Run the DSP test harness (compares ember output against C++ references)
ctest -R vst_dsp
```

### Stress Tests

```bash
# Run VST3 stress tests
ctest -R vst3_stress
ctest -R vst3_realtime_contract
ctest -R vst3_fuzz
ctest -R vst3_soak
```

### Block Partition Invariance

The DSP harness verifies that processing N samples as one block gives the same result as processing them as multiple sub-blocks (e.g., 1024 as 1×1024 vs 4×256 vs 16×64).

## Developer note: scripts a user wrote must be compiled untrusted

The inline sample code (`CodeGenCtx::audio.inline_samples`, which turns `audio_load_sample` and `audio_store_sample` into inline loads and stores instead of native calls) skips `ScopedContextGuard`. That is safe for scripts shipped with the program, but a host that compiles scripts written by its user (a plugin's own-scripts folder, a pasted filter) must compile them with `EmberModule::untrusted`, so the guarded path is used. It was found by Cinderbox's own test after the audio fast path merged (PR #83).

## Limitations

The current VST3 wrapper supports:
- ✅ f32 and f64 processing
- ✅ Stereo/mono/multi-channel
- ✅ Sample-accurate parameter automation
- ✅ MIDI input/output
- ✅ Latency/tail reporting
- ✅ State/preset serialization
- ✅ Hot reload with state migration
- ✅ Silence flags

Not yet supported:
- ❌ VSTGUI editor (no custom UI — use the DAW's generic parameter view)
- ❌ Multiple plugins per library (one plugin per .vst3)
- ❌ Sidechain buses (planned)
- ❌ Note expression (planned)

## Release Distribution & Code Signing

### Self-contained build and bundle layout

`examples/vst3_wrapper/CMakeLists.txt` builds `ember_gain.vst3` with no external SDK dependency using the MIT-compatible COM ABI in `examples/vst3_wrapper/vst3_abi.hpp`. Pass `-DEMBER_VST3_SDK_DIR=<path>` only when explicitly building against an external Steinberg VST3 SDK.

Bundle binary directories follow the VST3 specification per target platform:
- Linux x86_64: `VST3/ember_gain.vst3/Contents/x86_64-linux/ember_gain.so`
- Linux ARM64: `VST3/ember_gain.vst3/Contents/aarch64-linux/ember_gain.so`
- Windows x86_64: `VST3/ember_gain.vst3/Contents/x86_64-win/ember_gain.vst3`
- Windows ARM64: `VST3/ember_gain.vst3/Contents/arm64-win/ember_gain.vst3`
- macOS: `VST3/ember_gain.vst3/Contents/MacOS/ember_gain`

`tools/package_release.sh` automatically copies any `VST3/*.vst3` bundles present in `--build-dir` into the release archive under `VST3/`.

In `.github/workflows/release.yml`:
- **Linux x86_64** builds with `-DEMBER_BUILD_VST3=ON -DEMBER_BUILD_FILTER_PLUGIN=OFF -DEMBER_BUILD_MUSIC_PLUGIN=OFF` (no extra X11 dependency), runs `ctest -R '^vst3_' -LE soak`, and packages `VST3/ember_gain.vst3`.
- **Windows x86_64** and **macOS ARM64** remain `-DEMBER_BUILD_VST3=OFF` in release builds until verified and signed with the steps below.

### Remaining signing & notarization steps

#### macOS (Developer ID + hardened runtime + notarization)

1. Add a `Contents/Info.plist` for `ember_gain.vst3` (similar to `examples/filter_plugin/Info.plist.in`) and verify `-DCMAKE_OSX_DEPLOYMENT_TARGET=11.0`.
2. Provision Apple signing secrets in repository CI secrets:
   - Developer ID Application certificate (`.p12`) and password
   - Apple Team ID and notarization credentials (App Store Connect API key `.p8` / key ID / issuer ID, or app-specific password)
3. Sign with hardened runtime and the checked-in JIT entitlement template (`examples/vst3_wrapper/entitlements.mac.plist`):
   ```bash
   codesign --force --deep --options runtime --timestamp \
     --entitlements examples/vst3_wrapper/entitlements.mac.plist \
     --sign "Developer ID Application: <TEAM>" \
     build/VST3/ember_gain.vst3
   ```
   Note: on macOS, the DAW host process enforces hardened runtime policies on JIT memory (`MAP_JIT`) and third-party libraries; hosts that disable JIT or enforce library validation block runtime-compiled Ember scripts even when the plugin bundle carries `allow-jit`.
4. Submit for notarization and staple:
   ```bash
   ditto -c -k --keepParent build/VST3/ember_gain.vst3 ember_gain.zip
   xcrun notarytool submit ember_gain.zip --wait --keychain-profile "<PROFILE>"
   xcrun stapler staple build/VST3/ember_gain.vst3
   ```

#### Windows (Authenticode)

1. Provision a code-signing certificate (EV/OV `.pfx` or Azure Trusted Signing) in repository CI secrets.
2. Sign the `.vst3` binary before zipping:
   ```powershell
   signtool sign /fd SHA256 /tr http://timestamp.digicert.com /td SHA256 `
     build\VST3\ember_gain.vst3\Contents\x86_64-win\ember_gain.vst3
   ```
3. Flip `-DEMBER_BUILD_VST3=ON` in `release.yml`'s `build-windows-x64` job and run `ctest -R '^vst3_' -LE soak` (including `vst3_abi_validator_test` once built on MinGW).

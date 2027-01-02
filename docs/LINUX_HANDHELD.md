# Ember Pocket on Linux Handhelds

Ember Pocket runs natively on Linux handhelds (including RK3326 ArkOS / ROCKNIX devices such as the **R36S**, **RG36**, and **ANS13**) and desktop Linux using the exact same `console/core` ThinIR interpreter and `ec_*` C ABI as the Web PWA.

## Architecture

```
  scripts/*.ember + *.bmp   (host filesystem or embedded catalog)
            |
            v
  +-----------------------+
  |     console/core      |  ThinIR interpreter, 160x144 indexed FB,
  |  (ember_console_core) |  16-color palette, backlight/light plane,
  |                       |  8-voice audio event queue, BMP icon loader,
  |                       |  scoped cart catalog & launch handoff
  +-----------------------+
            |  ec_* C ABI (console/core/ember_console.hpp)
            v
  +-----------------------+
  |  console/linux/main   |  SDL2 nearest-neighbor video, 8-voice chiptune
  | (ember_pocket_native) |  audio callback, GameController/Joystick +
  |                       |  keyboard input, disk-backed JSON saves,
  |                       |  and zero-SDL2 --headless test mode
  +-----------------------+
```

`ember_pocket_native` runs identically on `aarch64`, `x86_64` and macOS. Games run as machine code where the machine allows it (see "The machine code of the games"), and on the portable C++17 ThinIR interpreter (`src/thin_interp.cpp`) everywhere else; both give the same result, unit by unit.

## Building

### Linux with SDL2 (Handheld or Desktop)

Install SDL2 development headers (`libsdl2-dev` on Debian/Ubuntu/Armbian):

```bash
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DEMBER_BUILD_VST3=OFF \
  -DEMBER_BUILD_POCKET_NATIVE=ON \
  -B build_linux
cmake --build build_linux -j "$(nproc)" --target ember_pocket_native console_bootloader_test
```

CMake automatically enables `EMBER_POCKET_SDL2` (and links `console/native/pocket_sdl.cpp`) when SDL2 is found. To force a headless-only build without SDL2, pass `-DEMBER_POCKET_HEADLESS_ONLY=ON`; such a binary has no SDL dependency and prints `built without SDL2` unless `--headless` is given.

A plain `cmake` configure (no option) does not build the console or its tests; it prints one line saying so and naming `-DEMBER_BUILD_POCKET_NATIVE=ON`. `tools/ci/test_console_hint.sh` checks that line.

The older flag names `-DEMBER_BUILD_LINUX_CONSOLE=ON` and `-DEMBER_LINUX_HEADLESS_ONLY=ON` remain as deprecated aliases and behave identically (CI still uses them).

### Source layout

| Path | Role |
| --- | --- |
| `console/native/pocket_host.hpp/.cpp` | SDL-free host layer: CLI, cart resolution, saves, market, watchdog, headless run, `pocket_main()` |
| `console/native/pocket_sdl.hpp/.cpp` | SDL2 windowed frontend (`run_sdl`); the only file that includes `<SDL.h>` |
| `console/native/market_client.hpp`, `save_format.hpp` | Header-only market client and `.epsav` format |
| `console/linux/main.cpp` | Thin Linux `main()` that passes `run_sdl` to `pocket_main()` |
| `console/linux/test_*.sh`, `toolchain-aarch64-rk3326.cmake` | Linux test harnesses and the RK3326 toolchain |

### Cross-Compiling for RK3326 (`aarch64-linux-gnu`, Cortex-A35) & QEMU Validation

For ArkOS / ROCKNIX devices using the Rockchip **RK3326** quad-core **ARM Cortex-A35** (**R36S**, **RG36**, **RG351MP**, **RGB20S**, **ANS13**), install the Debian/Ubuntu cross-compiler and QEMU user-mode emulator:

```bash
sudo apt-get update
sudo apt-get install -y g++-aarch64-linux-gnu qemu-user
# Optional, for full SDL2 aarch64 handheld binaries on Debian/Ubuntu:
sudo dpkg --add-architecture arm64 && sudo apt-get update && sudo apt-get install -y libsdl2-dev:arm64
```

Then configure with the RK3326 CMake toolchain file (`-mcpu=cortex-a35`):

```bash
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326.cmake \
  -DEMBER_BUILD_VST3=OFF \
  -DEMBER_BUILD_POCKET_NATIVE=ON \
  -B build_aarch64
cmake --build build_aarch64 -j "$(nproc)" --target ember_pocket_native console_bootloader_test
```

Or run the end-to-end RK3326 QEMU validation script, which cross-compiles for Cortex-A35, verifies the ELF architecture is `AArch64`, executes `console_bootloader_test`, `test_headless.sh`, and `test_live_run.sh` (all 7 shipped carts + aarch64 PortMaster zip) under `qemu-aarch64 -cpu cortex-a35`, and optionally compares framebuffer hashes against a native host build for cross-architecture bit-exact parity:

```bash
bash console/linux/test_qemu_aarch64.sh
# With x86_64 vs aarch64 Cortex-A35 frame-hash parity check:
bash console/linux/test_qemu_aarch64.sh --compare-native ./build_linux/ember_pocket_native
```

The aarch64 `ember_cli` runs scripts through the native AArch64 JIT (hello.ember exits 109). Under QEMU always use a coherent glibc runtime: on a multiarch host run `qemu-aarch64 -cpu cortex-a35 <bin>` (no `-L`); otherwise use `qemu-aarch64 -cpu cortex-a35 -L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib <bin>`. Never use plain `-L /usr/aarch64-linux-gnu`: it mixes the cross ld.so with the host libc and `pthread_create` hangs at startup. To run the whole ctest suite under QEMU, configure with `-DCMAKE_CROSSCOMPILING_EMULATOR="qemu-aarch64;-cpu;cortex-a35"`.

### Running Headless and Live-Run Tests

```bash
cd build_linux
ctest -R '^(console_bootloader|linux_console_headless)$' --output-on-failure
cd ..
bash console/linux/test_live_run.sh ./build_linux/ember_pocket_native
```

`console/linux/test_live_run.sh` drives the real `launcher.ember` bootloader across all 7 shipped games via D-pad + A/Start, exercises the SDL2 handheld `Select+Start` return-to-bootloader and quit lifecycle (R36S `640x480` and ANS13 `720x720`), unpacks and runs a PortMaster zip, and validates the web runtime's `launcher` default cart and ABI exports. Pass `--artifacts-dir <dir>` to save captured 3x PPM frames for visual inspection.

You can also invoke headless mode or run an automated SDL2 smoke test with dummy drivers:

```bash
./build_linux/ember_pocket_native --headless \
  --scripts-dir ./console/carts \
  --ticks 120 --seed 42

SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./build_linux/ember_pocket_native \
  --scripts-dir ./console/carts \
  --ticks 40 --seed 42 --dump-ppm /tmp/frame.ppm
```

## The machine code of the games (`--jit-level`)

The program turns a game into machine code when it loads it. How that code is written is the level: 0 is the plain way, 2 the lean one, which needs about half the time a tick on
the Cortex-A35 (Ridge Run on the ANS13: 1.28 ms a tick at level 0, 0.57 at level 2). The games are the same at every level, unit by unit and picture by picture.

- **The programs handed out for handhelds take level 2 by themselves**: the one of `tools/build_handheld_runtime.sh` (the web editor's "Export for handheld", the ArkOS folder) and the
  one in the PortMaster zip of a release. Every other build takes level 0, as before: `-DEMBER_JIT_LEVEL_DEFAULT=0|1|2` at the configure step says which. A build of your own for a handheld
  needs `-DEMBER_JIT_LEVEL_DEFAULT=2`, or the line below.
- **The way back for a player:** a text file `emberpocket/ember.conf` with the line `EMBER_JIT_LEVEL=0`. The start scripts of the ArkOS, ANS13 and PortMaster packages read it (they never
  run it). On the command line `--jit-level N` beats the variable. The `backend:` line in `emberpocket/log.txt` names the level: `backend: jit-arm64 level 2`.
- **After a crash the program goes back by itself:** a game that crashed the program at level 2 is started at level 0 from then on, whatever the setting says. If it crashes there, too, it
  runs on the interpreter once, and after a second crash for good. A new version of the program or of the game starts at the top again; `--jit-retry` does so at once.
- A game that makes a mistake (an index outside an array, endless recursion, too much work) is no crash: it stops with its message, line and column, the same at every level, and the
  program stays open.

## Display and Handheld Scaling

Ember Pocket renders a crisp **160x144** indexed-color framebuffer (10:9 aspect ratio) with optional per-pixel backlight and light-plane shading (`ec_display()` / `ec_light_plane()`).

By default, `ember_pocket_native` uses nearest-neighbor (`SDL_HINT_RENDER_SCALE_QUALITY=0`) **integer scaling** whenever the integer multiple fills at least 75% of the limiting screen dimension, and automatically falls back to aspect-preserving letterboxing on unusual resolutions:

| Device | Panel Resolution | Aspect | Default Scaling | Pixel Area | Fill |
| --- | --- | --- | --- | --- | --- |
| **R36S** (RK3326) | `640x480` | `4:3` | **3x integer** | `480x432` | 90% height, centered |
| **ANS13** (Square) | `720x720` | `1:1` | **4x integer** | `640x576` | 89% width / 80% height |
| Desktop 1080p | `1920x1080` | `16:9` | **7x integer** | `1120x1008` | 93% height, centered |

Pass `--fit` to stretch to the maximum aspect-preserving letterbox size instead of integer multiples, or `--scale N` / `--width W --height H` on desktop.

### Screen looks (the pixel shaders)

The screen is drawn like the web console's: a pixel-cell grid (each of the 160x144 pixels is a lit cell with a thin gap), a soft bloom around the bright fire colours, a vignette, the `backlight()` dimming, the `light()` plane and the Calm flash gain. The look runs on the GPU as **OpenGL ES 2.0 shaders**, with the same GLSL as the web page (`tools/display/display.js`, copied into `console/display/display_glsl.inc` by `tools/display/gen_native_display.cjs`, so the two cannot drift). The presets are the web's too (`tools/display/presets.json`):

| `--display` | Look |
| --- | --- |
| `soft` | Soft LCD: a faint cell grid, a vignette and soft halos. **The default on every platform, the handheld included.** |
| `crisp` | Clean pixels with a tight halo on the brightest colours. |
| `glow` | Warm glow: the whole fire ramp glows. |
| `off` | The flat picture: the exact palette, nothing added (the old native look, drawn on the CPU). |

The pixel-cell grid needs a screen scale of **3x or more**; below that it is off, as on the web (the R36S screen is exactly 3x, so it has the grid).

Choosing the look (highest priority first): `--display off|crisp|soft|glow` (anything else exits 2); the `EMBER_POCKET_DISPLAY` environment variable (an invalid value prints a warning and is ignored); the platform default, `soft`. Calm mode (the web's Calm setting: it scales down the flash gain and the bloom) is `--calm`, or `EMBER_POCKET_CALM=0|1`, with the same precedence. Press `F3` (or **L1 + R1** on a gamepad) to cycle `off`, `crisp`, `soft`, `glow` while running.

The look is not saved between runs; remembering it waits for GA-POCKET-02 (the native saved preferences).

If an OpenGL ES 2.0 context cannot be created (or the shaders fail to build) the app warns once and draws the flat screen instead:

```text
warning: display: OpenGL ES 2.0 unavailable (STAGE: REASON); drawing the flat screen
```

Everything else still works; only the looks are missing, and `F3` then prints `display: screen looks need OpenGL ES 2.0; drawing the flat screen` once instead of changing anything. `--display off` is the escape hatch for a broken GPU driver: it never asks for a GL context and draws the old flat picture byte for byte. A session started with `--display off` cannot turn a look on with `F3`; restart without it (`F3` prints `display: screen looks need a restart without --display off`).

**Quality ladder.** The ladder is frame time based, as on the web page, and it only removes the bloom passes, a small share of the frame. On a slow GPU it first tries the cheapest level (no bloom, level 2); level 1 (the wide halo dropped) is reached only when refining. It never drops the pixel-cell grid, the vignette or the backlight, and it tries again after a cart is loaded. It cannot help a GPU that is fill-bound on the composite and present blits (the Mali-G31 is the case to watch): there the fallback is `--display off` (or `EMBER_POCKET_DISPLAY=off`). A cheaper tier is a possible follow-up and is not built.

## Virtual Console Border (`--border`)

The window around the screen is a drawn Ember Pocket console, rasterised by the integer-only, SDL-free code in `console/shell/` (so it is identical on every CPU). It has two modes:

- **`handheld`**: the console body is placed so its screen well holds the integer-scaled screen. Nothing costs a scale step (R36S `640x480` still gets `3x`). Art that does not fit is clipped, the body is cropped below the bezel, there is no controls band, and the top stripe (LED, name, lines) is drawn only if it fits whole. With the status bar on (the default, next section) there is no body art at all: a flat bezel, the picture, and the bar above it.
- **`full`**: the portrait phone shell with the d-pad, A/B, START/SELECT, MENU and `?` controls, fitted to the window like the web `?embed=1&shell=1` page. It needs a window that fits a shell with at least 2 pixels per screen cell; smaller windows fall back to `handheld`.

A bare letterboxed screen (no art) is the automatic fallback with `--fit`, when the integer scale is not usable, or when every margin is under 2 px. The border art is only a frame: the screen pixels and every `fb_fnv` are unchanged by it.

Choosing the mode (highest priority first):

1. `--border handheld|full` (any other value exits 2).
2. The `EMBER_POCKET_BORDER` environment variable (`handheld` or `full`; an invalid value prints a warning and is ignored).
3. The platform default of the build: **`handheld` on Linux aarch64** (the handheld build) and **`full`** on every other platform (desktop Linux today).

The launchers (PortMaster, ArkOS, ANS13) pass `--border` only when `EMBER_POCKET_BORDER` is set (in `ember.conf` or the environment); without it the program takes the border kept in `settings.txt` by its settings screen, and with none stored the platform default, which is `handheld` on a handheld.

Window size: `full` without `--width/--height/--scale` opens the largest of `4x/3x/2x` whose shell fits the desktop (headless: `3x`, `632x833`); `--scale N` with `full` opens the shell for `N` pixels per screen cell. The cursor is hidden only in fullscreen when the mode is not `full`.

`--dump-window-ppm PATH` writes the whole composed window as a P6 PPM and prints, after `DONE`:

```text
WINDOW border=full mode=full size=1080x1920 cells=5 screen=140,423,800,720 shell=34,291,1012 renderer=cpu display=soft win_fnv=74bbe901
```

`display=` is the configured look (`off`, `crisp`, `soft` or `glow`; from `--display` and `EMBER_POCKET_DISPLAY`), not proof it was drawn. `renderer=` says what drew: `gles2` (the GL shader pipeline, the only one that draws a look), the SDL renderer name such as `software` (the flat fallback), or `cpu` for `--headless`. `--headless` uses the CPU compositor (the reference, always flat); with a display the dump reads back the rendered frame. A `renderer=cpu` or `software` window shows no look whatever `display=` says, and its `win_fnv` is today's golden. `console/linux/test_headless.sh` section 15 pins `win_fnv` for seven window sizes and states, on x64 and ARM64 under QEMU, and checks the software SDL readback equals the same goldens. `--dump-ppm` is still the 480x432 lit framebuffer.

`--dump-screen-state PATH` writes the final screen state (46,158 bytes: `EPSS`, version, look, ladder level, Calm flag, flash gain, backlight level shown, the indices, the light plane and the palette), which `console/tests/pocket_display_gl_test.cpp --compare-window` uses to rebuild the expected window.

### The status bar (`--status`)

With `--border handheld` the free rows go above the picture instead of below it, and one row of indicators sits there: the LED, the running game's name (the `EMBER POCKET` wordmark in the launcher), the red and amber stripe, then the time, Wi-Fi and the battery. Design, mockups and the numbers: `docs/planning/plan_STATUS_BAR.md`.

- **720x720 (ANS13):** the picture stays 640x576 and moves from (40, 72) to (40, 104): an even 40 px of bezel left, right and bottom, a 104 px bar on top. Other sizes follow one rule (plan 1.2). A wide window with no room above (1280x720) gets only the time, Wi-Fi and battery in the top corner of the right margin; 960x720 has no room and is unchanged.
- **Colour means attention.** Everything normal is one grey-blue. The battery turns amber with its number at 20% or less, and ember orange with a slow pulse (the only animation; steady with `--calm`) at 10% or less. A thermometer appears at 80 C (gone below 75 C). The LED turns amber for a second while a game saves, and while the Market downloads. Wi-Fi is three arcs when the link is up and a ghosted, crossed-out mark when it is not (also while the USB dongle is gone). On the charger the battery shows a bolt. The clock is hidden until the system clock has been set (year 2024 or later).
- **Readings** come from a worker thread (`console/native/pocket_status.hpp`): `/sys/class/power_supply/*` (battery capacity, charger), `/sys/class/net/*/operstate` of a Wi-Fi interface (found again on every poll, under any name), `/sys/class/thermal/*/temp`, and `localtime`. No process is started and no interface address or network name is ever read. The main loop does one atomic load per frame and uploads a small rectangle only when something changed; the row costs nothing while nothing changes. Wi-Fi signal strength (needs nl80211) and a volume gauge are later stages.
- **`--status on|off`** (and `EMBER_POCKET_STATUS=on|off`; the command line wins, a bad `--status` exits 2, a bad variable warns and is ignored). Default on. It applies only when the requested border is `handheld`: `--border full`, `--fit` and the bare screen keep their pixels, and `--status off` gives exactly the pixels of the plain handheld border (the goldens `160184cc` and `478530a7`).
- **12 or 24 hours:** `EMBER_POCKET_CLOCK=12|24`, else the system locale's time format, else 24-hour. The ANS13 launcher also turns on 12-hour time when EmulationStation's `ClockMode12` is true in its `es_settings.cfg` (that key name is an assumption, to be confirmed on the device).
- **Tests:** `EMBER_POCKET_STATUS_ROOT=DIR` replaces every source (files under `DIR/sys/class/...`, and `DIR/clock` holding `14:32`, or `2:32 12`). Headless runs without it use no readings, so a `--dump-window-ppm` never depends on the machine or the hour. The `WINDOW` line ends with `bar=X,Y,W,H` (the row's rectangle) when the bar is on. `EMBER_POCKET_STATUS_TRACE=1` prints a `STATUS upload x,y,w,h` line per row upload (the windowed run only).

### Mouse and touch in `full`

In `full` mode the drawn controls work with the mouse and with touch screens; `handheld` and the bare screen ignore pointers. The hit test is the same code the tests check against the web shell (`console/shell/shell_layout.hpp`).

- **Mouse**: the left button presses whatever is under the cursor (D-pad, A, B, START, SELECT). Drag on the D-pad to slide between directions, with the web's 0.25 deadzone and diagonals; the press stays captured when the pointer leaves the pad. Releasing the button anywhere (even outside the window) releases the press.
- **Touch**: each finger is its own pointer (up to 10), so A and a D-pad direction can be held together, or two buttons with two fingers. Only direct touch screens count; laptop trackpads are ignored. Mouse events SDL synthesises from touch are ignored so a finger never counts twice.
- **Keyboard and gamepad** keep working at the same time; pointer, key and pad bits are OR-ed each tick, and a tap shorter than one tick still registers.
- **MENU** (native only, top right of the controls): hold it for about 0.4 s to return to the launcher, exactly like holding Select+Start; a short tap is the pause screen (see "Message screens"). It does nothing in the launcher itself, so a touch user cannot quit by accident.
- **`?`** (top left of the controls) shows or hides the key-hint labels. They start on unless a touch screen is present.

Testing without a display: `--pointer-script "t:x,y,d|m|u;..."` feeds a scripted left mouse (down, move, up) in window pixels at tick `t` through the same handler (`console/linux/test_headless.sh` section 16). In `--headless` MENU has no effect, since headless has no chord.

## Controls

| Ember Pocket | Handheld / GameController | Keyboard Fallback |
| --- | --- | --- |
| D-Pad | D-Pad or Left Analog Stick (past 12,000 of 32,767) | Arrow keys or `WASD` |
| Left stick (`stick(0, ..)`) | Left analog stick, -127..127 after a deadzone (default 4096 raw, `EMBER_POCKET_STICK_DEADZONE` overrides) | `W A S D` |
| Right stick (`stick(1, ..)`) | Right analog stick | Arrow keys |
| **X** / **Y** (buttons 8, 9) | `X` (west) / `Y` (north) | `C` / `V` or `U` / `I` |
| **L1** / **R1** (buttons 10, 11) | Shoulders | `Q` / `E` |
| **L2** / **R2** (buttons 12, 13) | Triggers (digital on the ANS13; an analog trigger counts past half travel) | `R` / `F` |
| **A** | South (`A`) | `Z`, `J`, or `Space` |
| **B** | East (`B`) | `X` or `K` |
| **Start** | `Start` | `Enter` |
| **Select** | `Select` / `Back` | `Left Shift` / `Right Shift` |
| Pause screen (resume, start again, menu) | A short **tap** of **Select + Start** together or of **Guide/FN** (let go within 0.4 s); a second tap resumes | `P` |
| Return to Bootloader | Hold **Select + Start** or **Guide/FN** (~0.4s) | `F1` |
| Quit | Hold **Select + Start** or **Guide/FN** in bootloader | `Esc` |
| Toggle Fullscreen | -- | `F11` |
| Mute Audio | -- | `M` |
| Cycle the screen look (off, crisp, soft, glow) | **L1 + R1** pressed together: both down within 6 ticks of each other, one step per press of the pair. A cart can see the first shoulder for up to 6 ticks, and neither shoulder after the chord until both are released | `F3` |
| Click / touch the drawn controls | -- | `full` border only (see above) |

Pad diagnostics (plan_CONSOLE_STICKS 5.3, 5.6): at start-up and on every hot-plug the app prints `PAD name="..." guid=... path=controller|raw-ans13|raw-generic dz=4096` (not with `--quiet`). The raw-joystick fallback knows the ANS13 ("play_joystick": A b0, B b1, Y b2, X b3, L1 b4, R1 b5, L2 b6, R2 b7, Select b8, Start b9, left stick a0/a3, right stick a2/a1); any other raw pad keeps the old guess (hat 0, A b0, B b1, Select b6, Start b7, left stick a0/a1). `EMBER_POCKET_PAD_LOG=1` prints `PADRAW a0=.. a1=.. min=[..] max=[..]` once a second, which is how to measure a pad's drift at rest. `--input "t:mask[:lx:ly:rx:ry],..."` scripts the sticks too (mask bits 0..13, axes -127..127, used as is).

### Message screens (a game that stopped, the pause screen)

The program draws its own message screens over the game's last picture, in the console's look: the 160 x 144 picture, the console font, a panel with a title, a few lines and two or three choices worked by the pad (D-pad up and down, **A** to choose, **B** where it says; Start does not choose, because it belongs to the menu chord). They work with OpenGL (looks, Calm, the GPU's `@shader` picture as the ground) and without, in every border. A message is made from a copy of the game's last picture and its own 16 colours, so it never reads the game's code or memory again.

- **Stop screen.** When a game traps, the game stops ticking and the sound stops. The screen says in plain words what happened ("It looked for something that is not there."), then, for the author, the game's line, the file it is in when the game is made of several ("LINE 42 OF WORLD.EMBER IN ON_TICK"), and the reason the language gives ("BOUNDS CHECK: ..."), and offers **START AGAIN** (the game is loaded afresh; its saves are kept) and **MENU** (the launcher; in the launcher itself it is **QUIT**). A game that stops again within three seconds of starting twice in a row puts the cursor on MENU and says so. A button that is down when the game stops chooses nothing until it has been released once. Only a real trap opens it (a cart without a tick function does not). The trap line still goes to stderr, once.
- **Pause screen.** A short tap of the menu chord (**Select + Start** together, **Guide/FN**, the MENU button of the `full` border, or `P`) shows **RESUME**, **START AGAIN** and **MENU**; B resumes, and a second tap of the chord resumes. The game stops ticking and the sound stops (the audio device is paused, so music goes on from the same note), and on resume the clock restarts: no catch-up ticks. A hold of the chord (0.4 s) is still the way to the launcher. Start alone and Select alone still reach the games, which keep their own pause screens; the console only takes the chord, which the games never see. One thing cannot be prevented: a player who presses Start a moment before Select hands that Start to the game (the same is true of the hold today). The launcher has no pause screen.
- **Settings screen.** On the pause screen, **SELECT** pressed alone and let go (a Select that is part of the Select+Start chord does not count: the chord is the pause key) opens **SETTINGS**; **F2** opens it from the keyboard, also without the pause. Rows: **VOLUME** (0 to 10, 7 is the loudness the program always had), **SCREEN LOOK** (off, crisp, soft, glow), **BORDER** (handheld, full), **CALM**, **SHOW SPEED** and **GLOW DRAWN IN** (in how many steps the chip draws the glow in this start: 1, 3 or 7; PROCESSOR with `EMBER_HALO=cpu`, NONE in the flat picture; changing it asks for the next start: **TRY ANEW** lets the program find out what this handheld can do, **OLD WAY** goes back; on the ANS13, which draws it in one step, there is nothing to choose), then **BACK**. Up and Down choose a row, **Left and Right** change it (A changes it one step too, for a pad without them to hand), **B** or BACK returns to the pause screen; every change is visible at once and written at once. The speed counter is a small number in the top left of the game's picture (the pictures of the game per second; a game drawn by GPU `@shader` is not stamped, and a `SPEED pictures=N` line on stdout says the number every second). **The final timing:** the chord is a tap (under 0.4 s, on release) = pause, a hold of 0.4 s = the launcher, as before; the settings are one more press (SELECT) on the pause screen, so no new hold collides with the hold that leaves the game. The launcher has no pause screen, so it has no settings screen except by F2.
- **The settings file.** The choices are kept in `settings.txt` in the saves folder, one `key=value` line each (`volume`, `look`, `border`, `calm`, `speed`, `glow`). A write goes to `settings.txt.new` and is renamed over the old file, so a cut leaves the old or the new one. Lines the program does not know (comments, keys of a newer version) are kept in place; a value that is not valid gives that choice its default; a file with a control byte that is not text, or over 4 KB, is damaged (letters of other languages in a comment and the mark a PC editor puts before the first line are text) and means the defaults for all, and the next change replaces it. Order of power: **command line** (`--display`, `--border`, `--calm`, `--volume N`, `--show-speed on|off`), then **environment** (`EMBER_POCKET_DISPLAY`, `EMBER_POCKET_BORDER`, `EMBER_POCKET_CALM`, `EMBER_POCKET_VOLUME`, `EMBER_POCKET_SHOW_SPEED`), then the **file**, then the default; so the start scripts' variables still win over what the player chose on the screen; the launchers pass `--border` and `--display` only when `ember.conf` or the environment names them, so on a handheld the choices of the screen are kept. The look key (F3, L1+R1) and the SCREEN LOOK row are one choice: the row shows the look the key chose (only the row writes it to the file). A look of `off` that comes from the file still opens the OpenGL window and shows the flat look through it, so the row can leave `off` again at once; `--display off` and `EMBER_POCKET_DISPLAY=off` mean the flat presenter without OpenGL, as before. The `SETTINGS` line printed at start says what the window began with.
- **Focus lost.** A lost window focus (`SDL_WINDOWEVENT_FOCUS_LOST`) writes the save and shows the pause screen; the focus coming back does not resume, the player does. Only where there is a window system: the video drivers `kmsdrm`, `mali`, `rpi`, `vivante`, `fbcon` and a few more have none, and a focus event there is false, so they never pause by it (decided by `SDL_GetCurrentVideoDriver()`; `EMBER_POCKET_FOCUS_PAUSE=on|off` forces it). Without messages (`--messages off`) nothing pauses. `--lifecycle-script "T:blur;T:focus"` sends the events in tests.
- **`--watch FILE.ember`.** Runs the file and swaps every change into the running game with the core's hot swap (globals that kept their name and type keep their value, `@on_reload` runs, `@entry` does not): the file's time and size are looked at every 200 ms and a change must stand still for one more look. A change that does not compile leaves the old version running and shows **NOT SWAPPED** with the line and the reason; OK goes on. While the stop screen (a change that trapped) or NOT SWAPPED is up, the file is still looked at: the mended file swaps in and the screen goes, without a press. A change made while the window was still opening is taken at the first look. See the guide page "Develop Carts Locally".
- **A button held when a screen closes** is not shown to the game (or the launcher) until it has been released, so the A that chose MENU does not launch a game.
- **Suspend and quit.** `SIGTERM`, `SIGINT` and `SIGHUP` end the program in order: saves written, sound closed, exit code 0. A system event that sends the program to the background (`SDL_APP_WILLENTERBACKGROUND`, on platforms that send it) writes the save, stops the sound and shows the pause screen; returning waits on that screen. A gap of more than half a second between two turns of the main loop (a closed lid, `SIGSTOP`) is not played back as catch-up ticks. Linux sends the program no event when a lid closes: that part is proven only through `--lifecycle-script` and the signals, not on a real handheld.
- **A game that does not start** (launched from the launcher: a trap in `@entry`, a compile or load error) is back in the launcher with a "DID NOT START" screen (name, plain words, line and reason, OK).
- **The shader guard's news.** When the guard (`console/display/shader_pace.hpp`) draws a game without its graphics, a "NO GRAPHICS" screen says why, once for each start of the game, in plain words: they stopped the device last time (choices TRY AGAIN, which forgets the guard's record and starts the graphics afresh, and CARRY ON), they ran too slowly on this device (CARRY ON), or they could not be built here (CARRY ON). The old line on stderr stays. `EMBER_SHADER_PACE_SLOW_MS` and `EMBER_SHADER_PACE_BAD_MS` make the limits small (tests).
- **`--messages on|off`** (default on; with `--ticks` the screens are off unless it is given, so a stopped game still ends a scripted run with exit code 70). **`--lifecycle-script "T:bg|fg|term;..."`** and **`--test-message TICK`** are for tests: the first sends the system's lifecycle events at a tick, the second shows the example message of the interface below.
- **The interface for other messages** (the shader system's "drawn without its graphics" and "try again"): `console/native/pocket_message.hpp`. Build a `Message` (title up to 17 letters, `add(text, Tone)` lines which are wrapped, one to three choices with ids from `kMsgUserBase` up, a `cancel_id` for B) and hand it to `post_message(m, callback)` in `run_sdl` (declared before the shader code, so it can call it); the next tick shows it, the screen closes and `callback(id)` runs, so the callback may show the next message. `console/tests/pocket_message_test.cpp` and `console/linux/test_messages.sh` (ctest `pocket_message`, `pocket_messages_e2e`) show it working.

## Audio timing

While the main loop holds 60 Hz, notes are started sample-exactly at their tick time: the main loop's tick counter is anchored to the audio device's sample counter (the native twin of `web/console/audio.js` `startTime`, "option A"), so a note queued on tick N starts one tick (rate / 60 samples: 735 at 44.1 kHz, 800 at 48 kHz) after the one from tick N-1 whatever the SDL callback size or rhythm. This matters on handhelds whose ALSA dmix delivers callbacks in back-to-back pairs (the ANS13: one pair every ~21 ms), where starting every note at the next callback snapped notes to that grid. The cost is a delay of 12 ms plus the largest recent callback burst (about 35 ms on the ANS13, 12 ms plus two 512-sample buffers until a burst has been measured; the burst is clamped to 1500 samples at 44.1 kHz, scaled with the rate (1632 at 48 kHz), and forgotten after 5-10 s, and the delay only changes when the anchor is re-set). After a stall or a cart load the main loop runs its backlog ticks back to back; those ticks start at the next callback and the anchor is set on the first tick without backlog, so the delay returns to normal instead of staying inflated.

A loop that draws more slowly than it ticks (20 pictures a second, or a turn of 50 ms now and then) runs two or three ticks in one turn, so the first of them comes late. How much earlier its notes would have had to be planned is measured on every tick that has notes, and the anchor gets that much more delay, at most 34 ms, when it is next set; when the loop has run smoothly for 15 to 30 s the anchor creeps back by half a percent of the tempo. One stall of 70 ms and more is no rhythm and is not followed: its two or three notes start together. At its end the program says how it went: `NOTES ticks= late= moves= delay_ms=` (ticks that had notes; those whose notes had to start at the next callback; re-settings of the anchor; the mean way from a tick to its note). `late` and `moves` stay near 0 in a game that holds its 60 ticks.

A cart that runs over its tick budget (the frame counter advances one tick's samples, 735 or 800, the audio clock more) cannot be anchored: two re-anchors less than 120 ticks apart switch the scheduler to the old behaviour (start at the next callback) until the anchor has held for 240 ticks. `EMBER_POCKET_EVEN_AUDIO=0` forces the old behaviour always. The scheduler is `console/native/pocket_audio.hpp`, tested SDL-free by `pocket_audio_test`.

**Rate.** The synth renders at the audio device's own rate so nothing between the game and the speaker resamples (ALSA's `plug` layer converts by linear interpolation, which loses highs and adds images). The rate is `EMBER_POCKET_AUDIO_RATE` (32000 to 96000, or `auto`) when set; else the default device's rate when SDL can report it (SDL 2.24+, PulseAudio, CoreAudio, WASAPI; ALSA cannot); else 48000. On ALSA the hardware rate is read right after the device opens (through `plug` and `dmix`, before sound starts): when it differs from the opened rate the device is closed and opened once at the hardware rate (`source=alsa-hw`), so a dmix at 44100 needs no setting. That reading only counts when it is this game's own stream: the host compares `/proc/asound/card*/pcm*p/sub*/hw_params` and `status` before and after the open, and takes the stream that went from closed to open (or whose `owner_pid` is this process). When nothing identifies it (for example a dmix another program already holds), the first running stream stands in for it, which can be another program's, and the game only prints `hw=` and a warning worded "a hardware stream", without changing anything; set `EMBER_POCKET_AUDIO_RATE` then. A rate set in the environment is never changed. At start the `AUDIO` line reports `rate=` (the synth), `requested=`, `have=` (what SDL says), `hw=` (on ALSA, the hardware stream's rate; 0 = unknown) and `buffer=` (the requested callback size). If `hw=` differs from `rate=` the host warns that ALSA is resampling.

**Offline audio dump (`--dump-audio PATH`).** In `--headless` mode, `--dump-audio PATH` renders the cart's audio events deterministically through `AudioScheduler` (default 48000 Hz, or `EMBER_POCKET_AUDIO_RATE`; zero device-buffer offset, non-tripping deterministic filter clock, no timestamps in the file) as mono 16-bit little-endian PCM (raw samples if `PATH` ends in `.pcm`, standard 44-byte RIFF/WAVE otherwise) and prints `AUDIO_DUMP frames=N rate=R fnv32=0xXXXXXXXX` over the PCM16 sample bytes when `--quiet` is off. `--no-audio` writes exact silence.

**Web-vs-native parity.** Audio parity between `web/console/audio.js` (Web Audio in a browser) and `console/native/pocket_audio.hpp` is **perceptual rather than bit-exact**: browser render-quantum alignment (128 frames), oscillator startup quirks, RNG noise buffers, and platform libm rounding prevent identical samples across web and native. `pocket_audio_test` gates level, spectral band distance, sub-30 Hz share, envelope tail, cutoff energy, and aliasing against Chromium-derived reference metrics (see `docs/planning/plan_NATIVE_AUDIO_PARITY.md`).

**The way to the speaker.** The sound goes through SDL's audio. With `EMBER_POCKET_AUDIO_OUT=alsa` (environment, or a line in `emberpocket/ember.conf`) the synth writes to ALSA itself instead (`console/native/alsa_out.hpp`; libasound is opened at run time; if the device refuses, the log says so and SDL's way is taken). It opens the same device SDL opens (`AUDIODEV`, else `default`). Measured on the ANS13: after half a second in which nothing sounds, or of a pause, the sound thread sleeps until a note comes (33 ms a second less in a silent pause); SDL's thread that looks for new sound cards ten times a second is not started (5 ms a second less, always); a note after a silence is heard 82 ms after its key. It is off until somebody has gone through the list below; `kDirectByDefault` in `pocket_sdl.cpp` turns it on for the ARM handhelds. Pausing SDL's own device in a silence would win nothing: a paused SDL device goes on getting silence from SDL's thread, as many bytes a second as before (measured with SDL 2.26). The `AUDIO` line ends in `out=direct` or `out=sdl`; with the synth's own way a line `SOUND blocks=.. sleeps=.. underruns=..` follows at the end.

*A few minutes at the handheld, before it becomes the default.* What should happen stands behind each step.

1. Put the line `EMBER_POCKET_AUDIO_OUT=alsa` into `emberpocket/ember.conf` and start Ember Pocket. In `emberpocket/log.txt` the `AUDIO` line must end in `out=direct`; if it says `out=sdl`, the rest tests nothing.
2. Ridge Run, in play: the volume keys all the way down, then up again. Quieter step by step, silent at the bottom, louder again, no crackle.
3. Ember Pong, START for its pause (it is silent there, the sound thread sleeps after half a second). Wait three seconds, press volume up or down a few times, go on with START. The first sound is there at once and as loud as the keys say.
4. Ridge Run, in play: headset in, the sound moves to it and the speaker is silent; headset out, the speaker plays again.
5. The same in Ember Pong's silent pause: headset in, go on, the sound is in the headset. Once more with the headset taken out in the pause.
6. Ridge Run, in play: put the handheld to sleep, wait ten seconds, wake it. The game goes on and the sound is back within about a second. The same out of Ember Pong's pause.
7. Leave with Select+Start. The `SOUND` line in the log should say `sleeps=` more than 0 and `underruns=` few (one or two around the sleep are fine).
8. If something was wrong: take the line out of `ember.conf` and do the same step again. If it is wrong then, too, it is not this.

**Format.** On the ARM handhelds, when SDL's driver is ALSA, the device is asked for 32-bit whole numbers in stereo and the synth turns its floats into them itself (four at a time, with ALSA's rounding); everywhere else, and when the device refuses, it gets mono floats as before. `EMBER_POCKET_AUDIO_FORMAT=float|s32` overrides. The `AUDIO` line ends in `format=f32` or `format=s32x2`. What the sound thread costs, part by part, and how it got cheaper: `docs/planning/plan_SOUND_THREAD.md`.

**Buffer, and the device opened directly (ANS13, measured).** `EMBER_POCKET_AUDIO_BUFFER` (a power of two from 256 to 4096, default 512) sets SDL's callback size. Through ALSA's default (dmix) it changes nothing on the ANS13: the device keeps a period of 1024 and a buffer of 4096, and the sound thread takes 0.62 ms a frame in the launcher, of which the mixing loop of dmix itself, which reads the hardware ring one sample at a time, is half. Setting `AUDIODEV=plughw:0,0` (SDL reads that variable) opens the card without dmix: the thread takes 0.31 ms in the launcher with 512 and 0.17 with `EMBER_POCKET_AUDIO_BUFFER=1024` (Ridge Run: 1.47, 1.25, 1.06), and the device's buffer is 1024 or 2048 samples instead of 4096. Not the default, because it needs the card to itself (a second program playing at the same time would be refused or refuse us; not tried) and `0,0` is the ANS13's card; the format the card takes is 32-bit stereo and ALSA converts. `AUDIODEV=hw:0,0` does not work (the card takes no mono float): the game starts without sound.

## Re-measuring the tick budget

A cart may use 2,000,000 units of work in one `@on_tick` (`kDefaultTickBudget` in `console/core/ember_console.hpp`). The number comes from the ANS13's own speed: about 5.4 ns a unit for ordinary script code on its JIT, and a frame has about 11 ms for the game once showing and drawing the picture and a reserve for sound and the system are taken off (16.7 - 2.6 - 0.4 - 2.7 ms), so 11 ms / 5.4 ns is 2,000,000. It is the same on every backend and platform.

To measure it again on a device, copy `console_run` (built for the device), `tools/perf/calibrate_units.sh`, `tools/perf/input.txt`, `tools/perf/calib/raycast.ember` and the carts to it (keep the repository's layout, or pass `-c CARTDIR`) and run:

```
bash tools/perf/calibrate_units.sh ./console_run
```

The shell needs only bash with BusyBox `sed`, `awk` and `cut`. The script runs `console_run --backend jit --timing` on a fixed set of carts, prints the milliseconds a tick takes, the units it uses and the nanoseconds one unit costs, and suggests a budget from the formula above using the raycaster cart as the reference rate. A cart that fell back to the interpreter is reported and not measured. Run it again whenever the JIT gets faster (float registers, better code): a faster unit lets the limit rise further. Carts that draw mostly through natives cost more per unit than the raycaster (the natives charge far less than they cost; TODO.md lists the worst), so they stay slower than their units suggest.

The IDE's meter and `console_run`'s `COST` line estimate the p99 tick in milliseconds from its units at 5.4 ns (handheld) and 22 ns (browser interpreter) a unit; both numbers live beside the budget in `ember_console.hpp` and are mirrored in `web/console/editor.js`.

## `scripts/` Folder Layout and BMP Icons

On startup, `ember_pocket_native` checks `--scripts-dir` (or auto-detects `./scripts` next to the binary or in the current directory, falling back to the embedded catalog if an auto-detected folder contains no `.ember` carts) and registers it via `ec_set_scripts_dir()`. The Ember bootloader (`launcher`) dynamically enumerates all games in that folder with zero hardcoded game lists.

Supported layouts inside `scripts/`:

```
scripts/
  launcher.ember         # optional custom bootloader override
  last_ember.ember       # flat cart file
  last_ember.bmp         # matching icon for last_ember.ember
  my_game/
    main.ember           # or my_game.ember
    icon.bmp             # matching icon for directory cart
```

### BMP Icon Specification

- **Format**: uncompressed (`BI_RGB`) 8-bit, 24-bit, or 32-bit BMP (bottom-up or top-down), max 256 KiB.
- **Dimensions**: up to `32x32` for sprite-bank loading (`cart_load_icon`), up to `48x48` for direct blit (`cart_draw_icon`). Recommended: `24x24` or `32x32`.
- **Palette & Transparency**: RGB pixels map to the nearest color in the 16-color Ember Pocket palette. 32-bit BMPs use alpha `< 128` as transparent; 24-bit and 8-bit BMPs use `#FF00FF` magenta color-key as transparent.
- **Security**: cart names are restricted to safe identifiers, and symlinks escaping `scripts/` or cart subdirectories are rejected.

## Disk-Backed Saves

Each cart has 64 signed 32-bit save slots (`save(slot, val)` / `load(slot)`). `ember_pocket_native` persists them to:

- `--saves-dir <dir>/<cart_id>.sav`, or by default
- `$XDG_DATA_HOME/ember-pocket/saves/<cart_id>.sav` (`~/.local/share/ember-pocket/saves/<cart_id>.sav`).

Files use the same `ember-pocket-saves` version 1 JSON format as `web/console/saves.js` (including multi-cart exports copied directly from the Web PWA), so saves can be copied directly between the Web PWA and a Linux handheld. Dirty saves are flushed on launch handoff, bootloader return, normal exit, and `SIGINT`/`SIGTERM`.

## PortMaster Packaging (ArkOS / ROCKNIX)

Use `tools/package_portmaster.sh` to build a ready-to-install PortMaster zip archive:

```bash
bash tools/package_portmaster.sh \
  --bin build_aarch64/ember_pocket_native \
  --out ember-pocket-portmaster.zip
```

Unzip `ember-pocket-portmaster.zip` into your handheld's `ports/` directory (e.g. `/roms/ports/` on ArkOS or `/storage/roms/ports/` on ROCKNIX). It installs:

- `Ember Pocket.sh` - PortMaster launcher script with controller config and logging (`emberpocket/log.txt`).
- `emberpocket/ember_pocket_native` - native binary.
- `emberpocket/scripts/` - shipped `.ember` games and `.bmp` icons.
- `emberpocket/saves/` - persistent on-device save folder.
- `emberpocket/port.json` - PortMaster metadata.

The launcher passes `--display` only when `EMBER_POCKET_DISPLAY` is set (for example to `off` in `ember.conf`, from a custom launcher or a PortMaster mod). Without it the program takes the look the player chose on its settings screen (`settings.txt`), and with none stored it starts in `soft` (with the pixel grid).

## Linux Desktop Packaging (x86_64)

When `tools/package_release.sh` packages a Linux `x86_64` archive containing `ember_pocket_native` (including the `build-linux-x64` job in `.github/workflows/release.yml`), it also stages the freedesktop desktop entry and hicolor icons (and skips them when `ember_pocket_native` is absent or on other targets such as the ARM64 handheld archive):

- `share/applications/ember-pocket.desktop` (from `console/linux/ember-pocket.desktop`, launching `ember_pocket_native --border full` so desktop launches always use the `full` border)
- `share/icons/hicolor/192x192/apps/ember-pocket.png` (from `tools/pwa/icons/icon-192.png`)
- `share/icons/hicolor/512x512/apps/ember-pocket.png` (from `tools/pwa/icons/icon-512.png`)

To install from an unpacked release directory for the current user:

```bash
install -Dm755 bin/ember_pocket_native ~/.local/bin/ember_pocket_native
install -Dm644 share/applications/ember-pocket.desktop ~/.local/share/applications/ember-pocket.desktop
install -Dm644 share/icons/hicolor/192x192/apps/ember-pocket.png ~/.local/share/icons/hicolor/192x192/apps/ember-pocket.png
install -Dm644 share/icons/hicolor/512x512/apps/ember-pocket.png ~/.local/share/icons/hicolor/512x512/apps/ember-pocket.png
```

Handheld (`aarch64`) defaults are unaffected: PortMaster/ArkOS/ANS13 builds still default to `--border handheld` and are packaged by `tools/package_portmaster.sh` (or `tools/package_arkos.sh` / `tools/package_ans13.sh`).

## SDL2 Version Pin and Per-Platform Sourcing

`thirdparty/` does not vendor SDL2. The native runtime stays on **SDL2** (not SDL3) because PortMaster and handheld firmwares ship `libSDL2-2.0.so.0`.

- **Minimum runtime ABI floor:** SDL **2.0.9** (`libsdl2-dev_2.0.9+dfsg1-1_arm64.deb`, pinned by SHA-256 in `tools/make_oldglibc_sysroot.sh`). Newer symbols such as `SDL_GetDefaultAudioInfo` (SDL 2.24+) are weak-linked in `console/native/pocket_sdl.cpp` and checked in `.github/workflows/release.yml` so binaries still bind on older firmware.
- **Recommended pinned upstream release for bundled builds:** SDL2 **2.28.5** (`release-2.28.5`, matching the `libSDL2-2.0.so.0.2800.5` shipped on ANS13 firmware; source: `https://github.com/libsdl-org/SDL/releases/tag/release-2.28.5`). Pin the downloaded archive's SHA-256 in CI when each platform bundle job is wired up.

| Platform | Sourcing | Linking / Bundling |
| --- | --- | --- |
| **Linux x64 desktop** | Distro `libsdl2-dev` (CI and dev); optional pinned `release-2.28.5` source build for self-contained bundles (e.g. AppImage) | Dynamically links system `libSDL2-2.0.so.0` in release tarballs |
| **Linux ARM64 handheld** | Never bundled — uses device `libSDL2-2.0.so.0`. Old-glibc (2.28) builds use `tools/make_oldglibc_sysroot.sh` (SHA-256-pinned Debian 10 `2.0.9+dfsg1-1`); modern ARM64 CI uses `libsdl2-dev:arm64` | Dynamic `libSDL2-2.0.so.0` only |
| **Windows x64** (`GA-POCKET-03`) | MSYS2 `mingw-w64-x86_64-SDL2` (or pinned `release-2.28.5` MinGW devel archive) | Bundle `SDL2.dll` next to `ember_pocket_native.exe` |
| **macOS ARM64** (`GA-POCKET-04`) | Homebrew `sdl2` for local dev; pinned `release-2.28.5` source or Homebrew dylib for distributable `.app` bundles | Static link, or copy `libSDL2-2.0.0.dylib` into `Contents/Frameworks/`, rewrite install name to `@rpath/libSDL2-2.0.0.dylib` (`install_name_tool`), link with `-Wl,-rpath,@executable_path/../Frameworks`, and codesign the nested dylib before signing the `.app` |
| **iOS** (`GA-IOS-03`) | Build from pinned `release-2.28.5` source via CMake (`-G Xcode -DCMAKE_SYSTEM_NAME=iOS`) or a prebuilt `SDL2.xcframework` (device + simulator slices) | Static library / xcframework inside the app bundle (`EMBER_NO_JIT` build) |

**License:** SDL2 is licensed under the **zlib license**. Any bundle that redistributes SDL2 binaries (`SDL2.dll`, bundled/statically linked macOS dylib, iOS framework/static lib, or self-contained Linux bundle) must include SDL2's `LICENSE.txt` alongside the project's `LICENSE` and `THIRD_PARTY_NOTICES.txt`.

## Market Record Files and Export Checks

The handheld games folder (`emberpocket/scripts/`) uses two JSON record files with the same format (`console/native/market_client.hpp`):

- **`.market_meta.json`** — maintained by the handheld Market client when games are installed on the device.
- **`.market_meta.export.json`** — bundled inside exports created from the web page. Unpacking an export onto a card replaces only `.market_meta.export.json`, leaving `.market_meta.json` and the records for games installed directly on the handheld untouched. (Exports with only user-written games omit it.)

When a game loads (`console/native/pocket_backend.cpp`), the runtime checks both record files:

- If either file is present but unreadable or invalid JSON, the check fails closed for the entire folder.
- An `official` record is never taken on trust: the runtime re-hashes the `.ember` file on disk (SHA-256) and verifies the Ed25519 signature on every read. If either fails, the game is treated as a community game and runs on the interpreter.
- Signed display words (`title`, `author`, `tag`, `summary`, `changelog`, `shell`) are verified separately via `meta_signature`; a mismatch hides those words without blocking the game.
- If `.market_meta.json` is damaged when the client attempts to update it, the runtime first writes **`.market_meta.damaged`** and moves the corrupt file aside to `.market_meta.json.badN`. While `.market_meta.damaged` exists, games without a record run on the interpreter until reinstalled.

## Profiling the Screen Looks on the R36S

The launcher tees the app's output into `emberpocket/log.txt`. With the looks running, the app prints these lines (not when `--quiet`):

```text
DISPLAY gles2 renderer=<GL_RENDERER> version=<GL_VERSION> rgb=<r><g><b> highp=<0|1> vsync=<0|1> bloom=<0|1> max_tex=<N>
DISPLAY halo=<dispatch|passes|seven passes|processor> (<why>)
DISPLAY look=<off|crisp|soft|glow>
DISPLAY ladder level=<0|1|2> state=<state> mean=<ms> F=<ms>
```

- The `DISPLAY gles2` line is printed once at start: the GL renderer and version strings (spaces become `_`), the colour bits of the window (`rgb=888` or `rgb=565`), whether the fragment shader has `highp` floats, whether the swap interval (vsync) took, whether the halo's targets are framebuffer-complete (`bloom=0` means no bloom is possible), and `GL_MAX_TEXTURE_SIZE`.
- `DISPLAY look=` is printed each time `F3` / L1+R1 changes the look.
- `DISPLAY halo=dispatch|passes|seven passes|processor (why)` says how the glow is drawn. The ANS13's driver (r13p0), on which it was measured, draws it in one compute dispatch; every other driver draws with the programs of the seven small
  passes, the ones it always had. (The calls around them are new since 2027-01: only what changed in a picture is sent, the border is one draw. Should a handheld stay dark or show a wrong picture, write `EMBER_HALO=flat` into `emberpocket/ember.conf`:
  the flat picture without any of them.) Each pass costs the processor half a millisecond on these chips, so fewer are better where the driver can do it, and **a handheld can be asked to find out:**
  1. On the settings screen (pause, SELECT) choose the row GLOW and press Right: TRY ANEW. Or put the line `EMBER_HALO=try` into `emberpocket/ember.conf` (make the file if there is none). Then start Ember Pocket again; this start takes some seconds
     longer. The row then says in how many steps the glow is drawn, and in `log.txt` the line `DISPLAY halo=` says what was measured: `dispatch`, `passes` (three), or `seven passes` with the reason.
  2. What the program is about to try is written down first (`dw_*.txt` in `shader_programs`). Should the driver hang before anything was shown, the program starts itself again after fifteen seconds; should a picture stand still, switch the
     handheld off and on: the next start takes the surer way. Nothing has to be deleted. A way that was lost is tried again after twenty good starts, three times at most, and after an update.
  3. **To go back:** GLOW, OLD WAY; or take the line out again. From the next start on everything is as it was.
  `EMBER_HALO=compute` (the dispatch), `=gpu` (three passes), `=seven` or `=flat` says the way without any trial. The rules: `docs/planning/plan_DISPLAY.md`, 19.2.
- `DISPLAY ladder` is printed each time the quality ladder changes level (`0` full, `1` the wide halo dropped, `2` bloom dropped), with its state and the mean frame interval and the learned frame period `F`, in milliseconds. A handheld that keeps printing `level=2` is too slow for the bloom; the grid is never dropped, and if it is still slow use `--display off`.

If `log.txt` has no `DISPLAY gles2` line but a `warning: display: OpenGL ES 2.0 unavailable` line, the device fell back to the flat screen.

**Not verified on a device.** The shaders are tested on Mesa llvmpipe (x86-64 and ARM64 under QEMU) and on a desktop AMD GPU, against `tools/display/ref.py` (see `tools/display/README.md`). Nobody has yet run it on an R36S: the per-frame cost on the Cortex-A35 / Mali-G31, whether the Mali compiler accepts the shaders, and whether SDL gets a GLES2 context on KMSDRM there are all unverified. GA-POCKET-10 stays open until the cost is measured; if the ladder or `bloom=0` shows up in `log.txt`, please report the `DISPLAY` lines.

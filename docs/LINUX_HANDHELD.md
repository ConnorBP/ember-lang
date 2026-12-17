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

Because `console/core` executes Ember scripts through the portable C++17 ThinIR interpreter (`src/thin_interp.cpp`), `ember_pocket_native` runs identically on `aarch64`, `x86_64`, and macOS without JIT or executable memory requirements.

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

## Display and Handheld Scaling

Ember Pocket renders a crisp **160x144** indexed-color framebuffer (10:9 aspect ratio) with optional per-pixel backlight and light-plane shading (`ec_display()` / `ec_light_plane()`).

By default, `ember_pocket_native` uses nearest-neighbor (`SDL_HINT_RENDER_SCALE_QUALITY=0`) **integer scaling** whenever the integer multiple fills at least 75% of the limiting screen dimension, and automatically falls back to aspect-preserving letterboxing on unusual resolutions:

| Device | Panel Resolution | Aspect | Default Scaling | Pixel Area | Fill |
| --- | --- | --- | --- | --- | --- |
| **R36S** (RK3326) | `640x480` | `4:3` | **3x integer** | `480x432` | 90% height, centered |
| **ANS13** (Square) | `720x720` | `1:1` | **4x integer** | `640x576` | 89% width / 80% height |
| Desktop 1080p | `1920x1080` | `16:9` | **7x integer** | `1120x1008` | 93% height, centered |

Pass `--fit` to stretch to the maximum aspect-preserving letterbox size instead of integer multiples, or `--scale N` / `--width W --height H` on desktop.

## Controls

| Ember Pocket | Handheld / GameController | Keyboard Fallback |
| --- | --- | --- |
| D-Pad | D-Pad or Left Analog Stick | Arrow keys or `WASD` |
| **A** | South (`A`) | `Z`, `J`, or `Space` |
| **B** | East (`B`) | `X` or `K` |
| **Start** | `Start` | `Enter` |
| **Select** | `Select` / `Back` | `Left Shift` / `Right Shift` |
| Return to Bootloader | Hold **Select + Start** or **Guide/FN** (~0.4s) | `F1` |
| Quit | Hold **Select + Start** or **Guide/FN** in bootloader | `Esc` |
| Toggle Fullscreen | -- | `F11` |
| Mute Audio | -- | `M` |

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

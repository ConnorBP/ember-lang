# plan_STATUS_BAR: a status bar on the handheld screen

**Status:** stage 1 implemented 2026-12-22 on branch `feat/handheld-status-bar` (from `feat/console-jit-default`, 43b5d568); stages 2 and 3 and the device look are open. See "Implementation notes" at the end for where the code differs from this design.

**The request** (user, 2026-12-22): "currently on the 720 by 720 screen on our mobile game player, there's a gap bar at the bottom.
Instead of that, I would like that gap to be at the top and have indicators for battery and Wi-Fi, along with the time if possible, and
whatever else you think might be good for a status bar. Make them sleek, subtle, and stylish".

**Mockups** (drawn with the shell rasterizer's own integer code over pictures from the real binary, `--display soft`, exact window size), in
a work folder outside the repository:

| File | Shows |
|---|---|
| `mock_before_after.png` | today and the proposal, side by side |
| `mock_720_play.png`, `mock_720_launcher_charging.png` | a game, and the launcher on the charger |
| `mock_720_low_battery_wifi_off_hot.png`, `mock_720_battery20_saving.png` | warnings; the LED while saving |
| `mock_720_volume_charging_12h.png`, `mock_720_light_shell.png` | the volume gauge and 12-hour clock; the light palette |
| `mock_states_2x.png` | every state of the row, enlarged |
| `mock_640x480.png`, `mock_640x640.png`, `mock_854x480.png`, `mock_1024x768.png`, `mock_480x320.png`, `mock_1280x720_no_room_above.png` | other screens |
| `mock_options.png` | the layouts and type that were compared |

The code that drew them is `status_bar_proto.hpp` and `mock.cpp` in the same folder. It is a prototype to lift from, not product code. If it
and this plan disagree, this plan wins.

## 1. Layout

### 1.1 The ANS13 (720x720)

- The picture stays 640x576 (4x, whole pixels). It moves from (40, 72) to **(40, 104)**.
- The bezel is then the same 40 px on the left, the right and the bottom. The rest, 104 px, is one bar at the top.
- The bar holds one row, 16 px high, centred at y = 52. The row is exactly as wide as the picture (x = 40 to 680).
- Today's strip at the bottom goes away: it is 36 px of page colour under the cropped bezel, and it is what reads as a gap.

Two alternatives were drawn (`mock_options.png`). With the picture flush against the bottom edge (a 144 px bar) it looks as if it slipped
down, because the sides keep their 40 px. The even frame looks intended.

### 1.2 The rule for every size

Inputs: today's `viewport_rect(W, H, false)` with whole scale `k`, `side` = its left margin, `free = H - 144k`, `s = min(W, H)`.
Everything is integer division.

```
bottom = min(side, free * 2 / 7);  if (free - bottom < 32) bottom = max(0, free - 32)
bar    = free - bottom
cap    = max(12, s / 45 / 2 * 2)                       // height of the capitals, always even
if bar >= 28:   while (cap > 10 && cap * 5 > bar * 2) cap -= 2
                bar_h = min(bar, 8 * cap)              // tall window: bar and picture are centred together
                bar_y = bar_h == bar ? 0 : (free - bar_h) / 2;   screen.y = bar_y + bar_h
                row: x from max(cap, side) to W - max(cap, side), centre y = bar_y + bar_h / 2
elif side >= 11 * cap:  corner mode                    // no room above, wide margins
else:                   no bar: today's layout and pixels
stroke = max(2, (cap + 4) / 8)
```

| Window | Scale | Picture at | Bar | Under the picture | Capitals |
|---|---|---|---|---|---|
| 720x720 | 4 | 40, 104 | 104 | 40 | 16 |
| 640x480 | 3 | 80, 35 | 35 | 13 | 12 |
| 640x640 | 4 | 0, 64 | 64 | 0 (the picture fills the width too) | 14 |
| 854x480 | 3 | 187, 35 | 35 | 13 | 12 |
| 960x544 | 3 | 240, 80 | 80 | 32 | 12 |
| 1024x768 | 5 | 112, 35 | 35 | 13 | 14 |
| 1280x800 | 5 | 240, 58 | 58 | 22 | 16 |
| 1920x1080 | 7 | 400, 52 | 52 | 20 | 20 |
| 480x320 | 2 | 80, 32 | 32 | 0 | 12 |
| 720x1280 | 4 | 40, 416 | 128 at y = 288 | 288 | 16 |
| **1280x720** | 5 | 240, 0 (unchanged) | none: corner mode | 0 | 16 |
| **960x720** | 5 | 80, 0 (unchanged) | none: no room at all | 0 | - |

**Corner mode** (1280x720): the picture already uses the full height and does not shrink. Only the right group (time, Wi-Fi, battery, and
the heat mark when needed) is drawn, in the top right corner of the right margin, `cap * 3 / 2` from both edges. No name, LED or stripe.

### 1.3 The bezel art

With the bar on, the console body is not drawn, so nothing can be cut off:

- The bezel colour fills the whole window. No body, no rounded corners, no page strip, no `crop_y`.
- The dark well stays as a 2 px outline around the picture (none where the picture touches the window edge).
- The LED, name and stripe move into the row and are drawn whole.
- The wordmark appears in the launcher. In a game the game's name takes its place.

### 1.4 Screen glow and shells

- **Glow: nothing to match on the native build.** `DisplayGl::present` draws the border and then the composite inside the screen rect only,
  so halos end at the picture's edge. The bar stays still and evenly lit. If a later look spills light onto the bezel, it can light the bar
  the same way.
- **Light and dark:** the native frontend always uses the dark palette today. The bar takes the palette as a parameter, and the light one is
  covered by a golden. Its bezel is brighter, so it gets stronger ink (table in 2.2).

## 2. The row

```
(o) MOSSKEEP  ==============================  14:32  wifi  battery
LED  name      stripe (fills what is left)    right group, right-aligned
```

### 2.1 What is in it

| Item | Normal | Changes |
|---|---|---|
| **LED** | ember orange, as today | amber while a game saves (1 s, at most once every 10 s) or the Market downloads. This is the "small mark": no extra icon |
| **Name** | the running game's catalog title in capitals; the wordmark in the launcher | redrawn only when a cart is loaded. Too long: cut at a letter and ended with `...`, so that a stripe at least 2 x `cap` long remains |
| **Stripe** | the two console lines, thinner (2 px) and dimmed to 59% | **volume gauge** for 1.5 s after a volume change: speaker icon, lines lit to the level, the rest grey (stage 3) |
| **Heat** | absent | a thermometer at 80 C or more, gone below 75 C |
| **Time** | `14:32`, or `2:32` in 12-hour mode (no AM/PM) | once a minute. Hidden while the clock is unset (year before 2024) |
| **Wi-Fi** | a dot and three arcs | off: ghosted with a slash. Strength: weak arcs ghosted (stage 2; until then connected = all three) |
| **Battery** | an outline and a fill (22 steps at 720, 14 at 480) | power connected: a bolt in the text colour. 20% or less: amber, with the number beside it. 10% or less: ember orange, with a slow pulse |

Rules behind it:

- **Colour means attention.** Everything normal is one grey-blue. Amber and orange are kept for warnings, the LED and the brand stripe. That
  is why the charging bolt is not amber.
- **Nothing jumps.** Battery and Wi-Fi have fixed places. The time is right-aligned next to them, so 9:59 to 10:00 only grows to the left.
  Only crossing 20% (the number appears) moves the group.
- **No percentage above 20%.** The fill answers "enough?", and a second number beside the clock is noise.
- **The pulse** is a triangle from full to 55% and back over 4 s, on the battery and its number only, never while charging. With `--calm` it
  is a steady colour. It is the only animation.

Left out as clutter: date, seconds, a network name, a frame rate, a session timer, controller battery, a Bluetooth mark, notifications.

### 2.2 Type, icons and contrast

**Real pixels, on purpose.** Almost every game has its own readout line at the top of its picture, in the console's 3x5 font at 4x; Homefire
even shows a game clock there. The same font in the bar looks like a second game readout (`mock_options.png`, C). So the bar uses a thin,
rounded letterform at the panel's own resolution, and only the wordmark keeps the pixel font.

- It is our own stroke font: lines and rounded boxes on a 14-unit grid (table in appendix A). No third-party font and no licence.
- One stroke width (2 px at 720) for letters and icons.
- Straight strokes snap to whole pixels at every size, so they are crisp. Curves and diagonals use the shell's 4x4 coverage.
- Letters are as wide as they need; digits share one width.
- It is drawn by `shell_raster.hpp`'s integer `fill`, so x64 and ARM64 give identical pixels.

| Ink on the bezel | Dark (`#161a22`) | Contrast | Light (`#3a4254`) | Contrast |
|---|---|---|---|---|
| text and icons | `label` at 200/255 | 5.5 | `label` at 255 | 4.7 |
| ghost parts | 70/255 | 1.8 | 96/255 | 1.9 |
| stripe | 150/255 | 2.0 red, 4.2 amber | 200/255 | 1.8 red, 4.2 amber |
| low, 20% | amber at 220/255 | 7.7 | amber at 255 | 5.7 |
| low, 10% | `led_on` at 255 | 6.1 (pulse floor 2.7) | `led_on` at 255 | 3.5 |

Sizes at cap = 16: LED 12, battery 28x14 plus a 2 px tip, Wi-Fi 20x16, gap between icons 14, gap beside the stripe 20, letter gap 3.
Each scales with `cap` as in the prototype.

## 3. Readings

### 3.1 One quiet thread

`console/native/pocket_status.hpp`. A worker thread sleeps, reads a few small files, and publishes. The main thread never opens a file for
the bar. A driver can block (a USB dongle being pulled, a slow fuel gauge), and only the worker would wait. No process is ever started.

| Reading | Source | How often |
|---|---|---|
| charger | any `power_supply/*` of type Mains or USB with `online` = 1, or battery `status` = Charging | 5 s |
| battery level | `capacity` of the first supply of type Battery | 60 s, and at once when the charger state changes |
| Wi-Fi link | `net/*/operstate` | 5 s |
| Wi-Fi strength (stage 2) | nl80211 `GET_STATION` over a netlink socket, signal attribute only | 30 s |
| temperature | `thermal/thermal_zone*/temp` (type containing `cpu` or `soc`, else zone 0) | 15 s |
| time | `tzset`, `localtime_r` | the worker wakes at each minute boundary |

### 3.2 When things are missing

- **No battery** (a PC): no battery icon. Supplies with `scope` = Device (gamepads) are skipped. No `type` file: a name starting with `bat`.
- **No `capacity`:** `energy_now / energy_full`, else `charge_now / charge_full`, else no icon. Values are clamped to 0..100.
- **Empty, unreadable or odd file:** keep the last good value for 3 reads, then treat it as missing.
- **Full on the charger** (what the ANS13 reported today: 100, Full, ac/online 1): full with the bolt.
- **Wi-Fi interface:** every poll searches again for a `net/*` entry that has `phy80211` or `wireless`, or whose name starts with `wl`. A
  dongle that vanishes shows as off within 5 s and comes back by itself, under any name. Connected = `operstate` is `up`, or `unknown` with
  `carrier` = 1.
- **Wi-Fi slot:** shown when an interface exists or existed in this run, or when the Market is on (always on the ANS13). A device with no
  Wi-Fi at all shows no crossed-out icon.
- **Strength steps:** 3 arcs from -60 dBm, 2 from -72, else 1, with 4 dB of hysteresis. If the query fails: 3 arcs.
- **Exit:** set the stop flag, notify, wait at most 200 ms, then detach. The thread owns its state through a `shared_ptr`, so a stuck driver
  cannot hang the quit or touch freed memory.
- **Not Linux:** only the time, in the first version.

### 3.3 The 12 or 24 hour clock

The first that applies: `EMBER_POCKET_CLOCK=12|24`; the system locale's time format (`newlocale` and `nl_langinfo_l(T_FMT)` containing `%I`,
`%r` or `%p`); else **24 hours**. EmuELEC probably has no locale data. Its real setting is EmulationStation's "12-hour clock", so the ANS13
launcher reads that (`ClockMode12` in `es_settings.cfg`; the key name is **to be confirmed on the device**) and exports
`EMBER_POCKET_CLOCK`. The binary stays free of EmulationStation knowledge.

### 3.4 Privacy

On screen and in every log: only on or off and the number of arcs. The code never reads the interface's `address` or a network name. From
the nl80211 reply it takes the signal value and drops the rest (the reply also carries the access point's address).

## 4. Drawing cost

Host CPU time at 720x720, `-O2`, best of 40 runs (`bench` on the prototype):

| Work | Time |
|---|---|
| today's `draw_border` (once per relayout) | 15.5 to 16.1 ms |
| the new flat bezel (once per relayout) | 4.2 ms |
| the whole row | 1.5 ms |
| the time alone | 0.4 ms |
| copying a finished 640x24 row | 0.0013 ms |

A plain C loop is 4.9x slower on the ANS13 (ROADMAP, "Hardware"), so the row would cost about 7.5 ms there, half a frame. That is an
estimate, not a device measurement. So:

1. **The worker draws.** It keeps its own copy of the row (picture width by `cap + 8`) and redraws only the parts that changed: left (LED,
   name, stripe) or right (heat, time, Wi-Fi, battery), or the battery slot alone for a pulse step.
2. **The main loop** does one atomic load per frame. When the generation moved, it tries the lock (never waits; next frame is fine), copies
   the changed rectangle into `border_buf` and uploads it with the existing `update_border_rect` (GL) or `SDL_UpdateTexture` (flat).
3. **Nothing changed:** nothing copied, uploaded or presented. On GL a bar change sets `border_changed`, so it also shows on a still picture.
4. **Relayout** (start, resize, F11) draws the row directly on the main thread with the last readings.

Normal play: one small upload a minute. The pulse: 8 steps a second of the 31 px wide battery slot (plus its number), at 10% or less only.

## 5. Options

- `--status on|off` and `EMBER_POCKET_STATUS=on|off`: command line, then environment, then **on**. A bad `--status` exits 2; a bad
  environment value warns and is ignored, like `--border`.
- It applies only when the **requested** border is `handheld` and the layout is not bare. `--border full` (also when a small window falls
  back to the handheld layout), `--fit` and the bare screen keep their pixels.
- `off` gives today's layout and pixels exactly.
- `EMBER_POCKET_CLOCK=12|24` (3.3).
- `tools/ans13/Ember Pocket.sh` and the PortMaster launcher take `EMBER_POCKET_STATUS` from `ember.conf` or the environment, check it as
  they do `BORDER`, and pass `--status`.
- **For tests, `EMBER_POCKET_STATUS_ROOT=DIR`** replaces every source. Files are read under `DIR/sys/class/...`, and three plain files stand in
  for what is not a file: `DIR/clock` (`14:32`, or `2:32 12`), `DIR/signal` (dBm), `DIR/volume` (0..100). Anything absent is missing;
  the real system is never consulted.
- **Headless** runs without that variable use no readings (LED, name and stripe only), so a dump never depends on the machine or the hour.

## 6. Code

| File | Change |
|---|---|
| `console/shell/shell_spec.json` | a `native_only.status_bar` block: the numbers of 1.2 and the ink values of 2.2; regenerate with `gen_shell_spec.cjs` |
| `console/shell/shell_layout.hpp`, `tools/shell/shell_layout.cjs` | `layout_shell(..., bool status = false)`; `ShellLayout` gains the bar rect, row rect, `cap`, `stroke` and a corner flag. With the bar: `shell_*` = 0, `crop_y` = none, `stripe` = false |
| `console/shell/status_bar.hpp` (new) | readings struct, glyph table, icons, `draw_status_row`; integer-only, no SDL |
| `console/shell/shell_raster.hpp` | `draw_border` takes the flat bezel path when the layout has a bar |
| `console/native/pocket_status.hpp` (new) | sampler (a pure function of a root directory) and the worker |
| `console/native/pocket_sdl.cpp` | start and stop, `set_title` on every cart load, `note_save` at the save sites, the per-frame check, `sync()` before a window dump |
| `console/native/pocket_host.{hpp,cpp}` | options, help text, the headless compositor, `bar=X,Y,W,H` at the end of the `WINDOW` line when the bar is on |
| `console/native/market_client.hpp` | an atomic `busy()` around the refresh and install workers |

No stamped web input changes (`console/core`, `src/`, `extensions/`, carts, `CMakeLists.txt`) **as long as the new tests live in existing
targets**: `pocket_shell_test` can include `../native/pocket_status.hpp` for the sampler. A new test target would need both web modules rebuilt.

## 7. Tests

### 7.1 Existing values

| Test | Change | Why |
|---|---|---|
| `test_headless.sh` section 15, rows `hh640`, `hh720`, headless and SDL | add `--status off`; goldens `160184cc` and `478530a7` stay | proves "off is today" |
| same, the `--display off`, `--display glow`, `--calm` loop at 640x480 | add `--status off` | same golden |
| same, `full` rows, the `full` to handheld fallback, `--fit` | none | must stay byte-identical |
| `test_display_gl.sh`, `GOLDEN_HH640` and the handheld `gl_case`s | add `--status off` | they compare with a layout computed without the bar |
| `test_qemu_oldglibc.sh` line 183 | `screen=40,72` becomes `screen=40,104` | the bar is on by default |
| `pocket_shell_test` goldens, `pocket_display_gl_test`, existing rows of `shell_layout_vectors.json` | none | `status` defaults to false in the API |

### 7.2 New

- **Vectors:** every row of the table in 1.2 with `status: 1`, plus sizes one pixel around each threshold, JS oracle against C++.
- **Pixels** (`pocket_shell_test`): goldens for the states in `mock_states_2x.png` in both palettes; nothing painted outside the row rect or
  over the picture; an empty reading paints only LED, name and stripe; long and odd titles stay in bounds; redrawing a part equals a full
  redraw for every pair of states.
- **Sampler:** fake roots for charging, full, low, no battery, gamepad battery, no `capacity`, empty and garbage files, a vanishing and
  renamed `wlan`, a hot zone, an unset clock, 12 hours.
- **End to end** (`test_headless.sh`): 640x480, 720x720 and 1280x720 with a fake root, the same golden headless and through SDL; `--status`
  precedence and bad values; two runs without a root give identical bytes.
- **GL:** one `gl_case` with the bar on against the headless reference, and one bar change while the picture stands still.
- **Negative controls:** each new check must fail on a deliberate mutant (bar on under `full`, row off by one pixel, a stale battery kept
  forever, an address printed in a log).

## 8. Stages

1. **The bar:** layout, bezel, row, battery, Wi-Fi on and off, time, name, LED, heat, options, tests, docs (`docs/LINUX_HANDHELD.md`,
   `tools/ans13/README.txt`). This is the whole request.
2. **Wi-Fi strength** through nl80211. Kept apart because asking some USB drivers for the signal costs a USB transfer, and this dongle
   already drops. Ship it only if the drop log (`netwatch.sh`) shows no change over a long session.
3. **The volume gauge.** The ANS13's volume keys belong to the firmware, so the bar has to watch the ALSA mixer: open
   `/dev/snd/controlC0`, subscribe to its events and read the element (ioctls, no process, no new library). Muting with `M` shows it too.

**To read on the device first** (main session):

- the 12-hour key in `es_settings.cfg`, for stage 1;
- the temperature after 30 minutes of play. If it is normally near 80 C, raise the threshold so the mark does not nag;
- `amixer controls` before and after a volume key press, for stage 3.

**On the device after stage 1:** look at it; pull the charger and the dongle; compare `PERF` lines (`EMBER_POCKET_PERF=1`) in seconds where the
minute changes with the seconds around them.

## 9. Choices the user may want to turn around

- The battery percentage shows only at 20% or less. Always showing it is a one-line change.
- The game's name replaces the wordmark while a game runs.
- 24-hour time unless the system says 12.

## Appendix A. The glyph table

Units are half grid units: a capital's centre line runs from y = 0 to y = 28. A unit value `v` lands on pixel `round(v * (cap - stroke) / 28)`.
`LN(x0, y0, x1, y1)` is a line with round ends. `RO(x0, y0, x1, y1, tl, tr, br, bl)` is a rounded-box outline with four corner radii. `RR` is
the same with a box that is left out (`x0, y0, x1, y1`). `DT(x, y)` is a dot. The first number is the glyph's width. Lower case draws as
capitals; an unknown character is a space.

```cpp
{'0',16,1,{RO(0,0,16,28,8,8,8,8)}},
{'1',16,2,{LN(9,0,9,28),LN(3,6,9,0)}},
{'2',16,3,{RR(0,0,16,16,8,8,8,8,-9,8,13,40),LN(14,13,0,28),LN(0,28,16,28)}},
{'3',16,2,{RR(0,0,16,14,7,7,7,7,-9,6,7,40),RR(0,14,16,28,7,7,7,7,-9,-9,7,22)}},
{'4',16,3,{LN(11,0,0,20),LN(0,20,16,20),LN(11,0,11,28)}},
{'5',16,3,{LN(15,0,2,0),LN(2,0,1,12),RR(0,11,16,28,8,8,8,8,-9,13,6,22)}},
{'6',16,2,{RR(0,0,16,28,8,8,8,8,8,6,40,16),RO(0,11,16,28,8,8,8,8)}},
{'7',16,2,{LN(0,0,16,0),LN(16,0,6,28)}},
{'8',16,2,{RO(1,0,15,13,6,6,6,6),RO(0,13,16,28,7,7,7,7)}},
{'9',16,2,{RO(0,0,16,17,8,8,8,8),RR(0,0,16,28,8,8,8,8,-9,12,8,22)}},
{'A',18,3,{LN(0,28,9,0),LN(9,0,18,28),LN(3,19,15,19)}},
{'B',16,2,{RO(0,0,15,14,0,7,7,0),RO(0,14,16,28,0,7,7,0)}},
{'C',16,1,{RR(0,0,16,28,8,8,8,8,9,8,40,20)}},
{'D',16,1,{RO(0,0,16,28,0,9,9,0)}},
{'E',13,4,{LN(0,0,0,28),LN(0,0,13,0),LN(0,14,11,14),LN(0,28,13,28)}},
{'F',13,3,{LN(0,0,0,28),LN(0,0,13,0),LN(0,14,11,14)}},
{'G',16,3,{RR(0,0,16,28,8,8,8,8,9,8,40,15),LN(9,15,16,15),LN(16,15,16,20)}},
{'H',16,3,{LN(0,0,0,28),LN(16,0,16,28),LN(0,14,16,14)}},
{'I',0,1,{LN(0,0,0,28)}},
{'J',12,2,{RR(0,0,12,28,7,7,7,7,-9,-9,40,20),LN(12,0,12,21)}},
{'K',16,3,{LN(0,0,0,28),LN(15,0,0,17),LN(6,11,16,28)}},
{'L',12,2,{LN(0,0,0,28),LN(0,28,12,28)}},
{'M',20,4,{LN(0,28,0,0),LN(0,0,10,17),LN(10,17,20,0),LN(20,0,20,28)}},
{'N',16,3,{LN(0,28,0,0),LN(0,0,16,28),LN(16,28,16,0)}},
{'O',17,1,{RO(0,0,17,28,8,8,8,8)}},
{'P',15,2,{LN(0,0,0,28),RO(0,0,15,16,0,8,8,0)}},
{'Q',17,2,{RO(0,0,17,28,8,8,8,8),LN(10,21,18,30)}},
{'R',16,3,{LN(0,0,0,28),RO(0,0,15,15,0,7,7,0),LN(8,15,16,28)}},
{'S',16,2,{RR(0,0,16,14,7,7,7,7,8,7,40,40),RR(0,14,16,28,7,7,7,7,-9,-9,8,21)}},
{'T',16,2,{LN(0,0,16,0),LN(8,0,8,28)}},
{'U',16,3,{RR(0,0,16,28,8,8,8,8,-9,-9,40,19),LN(0,0,0,20),LN(16,0,16,20)}},
{'V',18,2,{LN(0,0,9,28),LN(9,28,18,0)}},
{'W',24,4,{LN(0,0,6,28),LN(6,28,12,4),LN(12,4,18,28),LN(18,28,24,0)}},
{'X',16,2,{LN(0,0,16,28),LN(16,0,0,28)}},
{'Y',16,3,{LN(0,0,8,14),LN(16,0,8,14),LN(8,14,8,28)}},
{'Z',16,3,{LN(0,0,16,0),LN(16,0,0,28),LN(0,28,16,28)}},
{':',0,2,{DT(0,9),DT(0,21)}},
{'.',0,1,{DT(0,27)}},
{',',2,1,{LN(2,26,0,31)}},
{'?',15,3,{RR(0,0,15,15,7,7,7,7,-9,7,8,40),LN(7,15,7,19),DT(7,27)}},
{'/',11,1,{LN(11,0,0,28)}},
{'(',6,1,{RR(0,-2,14,30,7,7,7,7,6,-9,40,40)}},
{')',6,1,{RR(-8,-2,6,30,7,7,7,7,-20,-9,0,40)}},
{'\'',0,1,{LN(0,0,0,6)}},
{'-',9,1,{LN(0,15,9,15)}},
{'!',0,2,{LN(0,0,0,18),DT(0,27)}},
{'+',12,2,{LN(0,15,12,15),LN(6,9,6,21)}},
{'%',18,3,{RO(0,0,7,10,3,3,3,3),RO(11,18,18,28,3,3,3,3),LN(15,1,3,27)}},
{'&',18,3,{RO(2,0,12,12,5,5,5,5),RO(0,12,13,28,7,7,7,7),LN(9,12,18,28)}},
```

## Implementation notes (stage 1, 2026-12-22)

Where the code differs from the design above, or settles a point it left open:

- **Constants live in `console/shell/status_bar.hpp`**, not in a `native_only.status_bar` block of `shell_spec.json` (the generator would have needed new output for numbers only one header uses). The layout rule is `status_geometry()` in `shell_layout.hpp`. A JS oracle row set for it (`shell_layout_vectors.json`) is not written: the table of 1.2 is checked in `pocket_shell_test` (every row, plus a sweep of sizes and the thresholds).
- **`ShellLayout`** gained `bar, corner, cap, stroke, bar_y, bar_h, under, frame` and `row` (the rectangle the row ever paints). The `WINDOW` line's `bar=X,Y,W,H` is that row rectangle.
- **The worker draws into a private window-sized copy** (2 MB at 720x720) and publishes the union of changed rectangles; `row_dirty()` compares two states and returns the rectangle to redraw (a new minute: the time only; the pulse: the battery and its number; a change that moves other items: the whole row). A test proves the partial redraw equals a full redraw for every pair of states.
- **The title** is the catalog title of the running cart (its id when the catalog has none); the launcher shows the wordmark. In corner mode there is no name and no LED.
- **A window dump waits for the worker** (`StatusBar::sync`, at most 1 s) and freezes the LED, so `--dump-window-ppm` is deterministic in the windowed path too; the software SDL readback equals the headless pixels.
- **`EMBER_POCKET_STATUS_TRACE=1`** prints one `STATUS upload` line per row upload (a test aid for "no redraw when nothing changed" and "a change reaches a still picture").
- **Open on the device:** the 12-hour key (`ClockMode12` is assumed in `tools/ans13/Ember Pocket.sh`), the heat threshold, the look, and the `PERF` comparison.

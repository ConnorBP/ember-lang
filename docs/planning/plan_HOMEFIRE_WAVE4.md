# HOMEFIRE wave 4: a higher furniture limit and rotating dream games

Status: decided, 2026-12-11. Every default of section 10 is taken; the looks are P2, F2, S1, H2 and B1. The cart changes land as the commits of section 8.

**Baseline.**
- Branch `p4/homefire` at a0f472e. The cart includes the music commit: `console/carts/homefire.ember` is 184,736 bytes and 5,405 lines.
- Every change is described by its text, not by its line number. The `homefire.ember:N` references below were taken before the music commit and are approximate; the text each one names is what matters.

**Short names.**
- **CART2** is docs/planning/plan_CART2_LIFESIM.md.
- **RC** is docs/planning/plan_RETRO_CONSOLE.md.
- **MK** is docs/planning/plan_MUSIC_KIT.md.

**The requests** (user, 2026-12-09):
> "maximum furniture to a room should be increased a little, it blocks you from adding more stuff when there is plenty of floor space and wall space to spare. And let's add some more dream sequence bonus minigames to night time that switch out interchangeably for some more variety."

**Order** (user, 2026-12-10): "Do both in parallel". The two HOMEFIRE requests build on the music commit (G2), because every one of these changes edits `homefire.ember`.

**Rulings already made that this plan applies** (the user, 2026-12-10, in the feature backlog):
- Cart size budgets will be measured on compiled output, not on source bytes. Comments and whitespace will not count.
- The core source cap (`kMaxSourceBytes` 262,144, `console/core/ember_console.hpp:29`) rises to at least 1 MiB, or is removed.
- The core source cap is now 1,048,576 bytes and CART2 2.12 counts compiled output: at most 45,000 code ops and 40,000 literal bytes (`ec_stat(14)`, `ec_stat(15)`). Compile time is the separate, binding gate.

---

## 0. Summary

**Furniture: option B.**
- Floor caps go from `[8, 12, 16, 20]` to `[10, 15, 20, 24]`. Wall caps go from `[2, 3, 4, 6]` to `[3, 5, 7, 9]`.
- Wall items 7 to 12 are saved in bits 9-17 of slots 8..13. Those bits are zero in every save written today.
- A guard keeps the caps within the array sizes.
- `HF_VERSION` stays 1. The version-1 layout is a strict subset of the new one, so the "migration" is the existing decode.
- Measured (section 2.5): all 14 save fixtures load in the new cart and write slots 0..47 exactly as today's cart does, and the new-game words at tick 31 are the CART2 2.9 words, with slot 63 = 1,847,381,472.
- Older builds still load wave 4 saves. Their next autosave drops anything above their own caps (section 2.6).

**Dream: four games that take turns, one per night.**
- The games are stars (today's game), counting sheep, fireflies and the pillow pile.
- A fixed 12-night table decides the game. A game that was played is never offered again the next night.
- Each game keeps its own best score, in slot 42.
- The stars round and the saves it writes are byte-for-byte as today.

**Budget.**
- Size is measured on compiled output (section 4). Compile time is the real limit: the furniture and the three games add a few to about 18 ms to a load, depending on module and node (section 5.1).

**Time per tick.**
- The `home` run is unchanged: the goldens c2aa980c, 421b3331 and 717ee4b0 are identical.
- A dream tick costs 0.3 to 0.6 of a room tick.
- A full 8x8 house with 4 more items costs about 1,000 more units per tick on the measured layout. That is roughly 0.05 to 0.3 ms on wasm2js, an estimate from unit rates: the loaded wasm2js run could not resolve it.
- A full 8x8 house on wasm2js is already over the 4.0 ms row at today's 20 items. That predates this wave and applies only to the fallback module.

**Decisions.** All of D1-D8 of section 10 take their recommended default. The looks are P2, F2, S1, H2 and B1 (section 3.7).

---

## 1. What was checked

The design's claims were re-checked against the cart. Where the measurement differs from an earlier claim, it is marked "correction".

| Claim | Where it was checked |
|---|---|
| "HOUSE IS FULL" comes from `HOUSE_CAP`, not from the 24-entry arrays | `homefire.ember:3454` (toast 28, text at :1618); caps at :148-149 |
| "WALLS ARE FULL" comes from `WALL_CAP` | `homefire.ember:3452` (toast 29, text at :1619) |
| Floor arrays hold 24 items; wall arrays hold 6 | arrays `i64[24]` at :289-292 and `i64[6]` at :294-295 |
| Caches are 24 entries | `u8[24]` at :323-335 |
| Clamps use 24 and 6 | `rebuild` :1711 and :1729; `layout_sum` :1797 and :1800 |
| Load clears 24 and 6 entries and enforces the caps | `load_items` :4059-4084 (caps at :4061, :4069, :4080) |
| Save packs one item per slot | `pack_words` :3954-3956 |
| The new-home layout clears 24 and 6 | `starter_layout` :5235-5237 |
| The DESIGN bar shows `ITEMS n/cap` | :4191-4192 |
| Bit 24 of the reach mask is Wick's tile | `reach_mask` :3151-3158; bit 24 set at :3157 |
| Caps up to 24 need no change to the arrays or save slots | the highest cap today is 20, and slots 34..37 exist and are written as 0 (:3945, :3955-3956) |
| The version check is slot 0 == `HF_MAGIC + HF_VERSION` | `load_game` :4023-4031 |
| The checksum covers slots 0..37 and is stored in slot 63 | `checksum38` :3937-3941, :4031 |
| Older readers mask the wall bits they know about | :4073-4075 (`v & 15`, `(v >> 4) & 31`) |
| Older readers mask the dream best | `load_ext` :4001-4014 (`& 1023` at :4013) |
| Slots 42..46 are written as zero today | `pack_ext` :3988-3995 |
| How the dream works today: phases, rules, reward | :4976-5198 (`dream_ready` :4981, `tick_dream` :5004, `dream_play` :5018, `dream_end` :5100, drawing :5114-5197); constants :166-183; state :482-508 |
| All 14 save fixtures load the same in the old and new carts, with identical slots 0..47 after a DESIGN round trip | measured (section 2.5) |
| The new-game words at tick 31 are unchanged | measured: the same nine non-zero words in both carts, slot 63 = 1,847,381,472 (CART2 2.9) |
| `home` gives the same FNVs, avg units 19,203 and records 0 on the new carts | measured ( `ec_stat(3)` is masked, so c2aa980c prints as 42aa980c) |

**Corrections and additions:**

1. **The per-item cost.**
   - Units: 24,874 to 25,859 per tick in idle DESIGN when going from 20 to 24 items (+985, about 246 per item).
   - Times: wasm EH +0.016 ms (run 1) and +0.037 ms (run 2). On wasm2js the change was within noise. Section 5.2 has the tables.
   - An early +1.1 ms DESIGN step measured on the fallback module comes from the layout, not from the item count. The save `s24` hides Wick behind an ARMCHAIR at (7,1), so the x-ray runs every tick (28,862 units against 26,226 on a 24-item, 9-wall layout that does not hide him).
2. **`DREAM_TICKS` would be half dead under a per-game length table.**
   - The stars ramp would still read `DREAM_TICKS` (:5035-5039), while the round length would come from `DR_LEN`.
   - The plan keeps `DREAM_TICKS` as the stars round and adds one tunable for the others (section 3.2).
3. **When an older build drops items, that is a real path on the page, not a theory.**
   - The page cold-loads a cart from the player's saved **draft** when one exists: `web/console/app.js:48` defines the key, and :847-849 prefer the draft to the shipped source.
   - The saves key is shared by every tab on the origin.
   - So two things can run wave 3 code against wave 4 saves: a tab opened before the deploy, and a player's old HOMEFIRE draft (section 2.6).
4. **The budget** is compiled output, not source bytes (see the top of this plan).

---

## 2. Furniture

### 2.1 What stops the player today

- The floor refusal is the tuning constant `HOUSE_CAP = [8, 12, 16, 20]` (:148), checked at :3454.
- The wall refusal is `WALL_CAP = [2, 3, 4, 6]` (:149), checked at :3452.
- The rooms are 5x5 to 8x8 (`HOUSE_N` :145). CART2 2.10 lists the caps as tuning defaults.
- The real 20-item 8x8 fixture (`console/tests/fixtures/homefire_v1_day9_h15.txt`) covers 28 of the 63 free tiles. So **35 tiles are empty when the game says HOUSE IS FULL.**
- Today's wall caps fill 22-40% of the wall segments.
- The user's own room, `console/tests/fixtures/homefire_v1_day4_cot.txt` (5x5, 81 beads), holds 7 of 8 floor items and 2 of 2 wall items. It is exactly the room in the complaint.
- An exact solver found that a room filled half with 1x1 and half with 2x1 items holds 12, 16, at least 22 and at least 28 items (5x5 to 8x8) while every item stays reachable.

### 2.2 The chosen limits (option B)

| Room | Free tiles | Floor cap, old to new | Wall segments (2N-1) | Wall cap, old to new | Bare segments left |
|---|---|---|---|---|---|
| 5x5 | 24 | 8 to **10** | 9 | 2 to **3** | 6 |
| 6x6 | 35 | 12 to **15** | 11 | 3 to **5** | 6 |
| 7x7 | 48 | 16 to **20** | 13 | 4 to **7** | 6 |
| 8x8 | 63 | 20 to **24** | 15 | 6 to **9** | 6 |

- The floor rises about 25% (20% in 8x8). That is about one item per 2.5 free tiles, below every half-and-half packing limit, so a room never has to become a maze to reach its cap.
- The wall rule is 2N-7, which always leaves 6 bare segments.
- 24 is the existing array and slot ceiling, so the floor needs no array or slot change.

### 2.3 Code changes

The changes are described by their text. The furniture prototype measured +149 source bytes.

1. `const HOUSE_CAP: i64[4] = [10, 15, 20, 24];` and `const WALL_CAP: i64[4] = [3, 5, 7, 9];` (:148-149).
2. Two helpers carry the array-size guards, and every use goes through them:
   - `fn floor_cap() -> i64 { return min_i64(HOUSE_CAP[g_house], 24); }`
   - `fn wall_cap() -> i64 { return min_i64(WALL_CAP[g_house], 12); }`
   - The uses are `buy_card` (:3452, :3454), `load_items` (:4061, :4080) and the DESIGN top bar (:4192).
   - With the helpers the top bar never shows a cap the game will not honour. The prototype put `min_i64` inline and left the top bar unguarded.
   - **Why the guard matters:** CART2 2.11 documents `HOUSE_CAP` as a tunable. Today a creator who sets it above 24 traps when placing the 25th item: `place_floor` writes `ob_k[24]` (:3290-3300); the trap is "bounds check: index out of range".
3. `wall_k` and `wall_s` become `i64[12]` (:294-295). Everything that uses 6 moves to 12:
   - the `rebuild` clamp (:1729);
   - the `layout_sum` loop (:1800);
   - the clear and decode loops in `load_items` (:4064, :4072);
   - `starter_layout` (:5237).
4. **Pack** (:3954): `w[8 + i % 6] += (wall_k[i] + wall_s[i] * 16) << (9 * (i / 6));`
5. **Unpack** (:4072-4073): `let v: i64 = (w[8 + i % 6] >> (9 * (i / 6))) & 511;` The duplicate, door and segment checks at :4074-4081 stay unchanged.
6. **No change** is needed to:
   - the floor arrays and caches (they stay at 24);
   - `reach_mask` (item bits 0..23 never reach Wick's bit 24, :3157);
   - `lamp_off` (one bit per item, :315);
   - the prices, the items or any sprite;
   - `COZY_FULL` (36, :130). A full house may reach it sooner; it is a cap, not a goal.

### 2.4 Save layout, wave 4

The magic word, `HF_VERSION`, the checksum and the extension block's magic are all unchanged.

| Slot | Version 1 (CART2 2.9, 2.9.1) | Wave 4 |
|---|---|---|
| 0 | `HF_MAGIC + 1` = 1,212,547,073 | **unchanged** (the version check) |
| 1..7 | day, hour, goals, tutorial; beads; xp; house and styles; needs; garden | unchanged |
| 8..13 | wall item i = slot - 8: kind in bits 0-3, segment in bits 4-8. Bits 9-30 are 0 | wall item i (0..11) is in slot `8 + i % 6`, bits `9 * (i / 6)` to `9 * (i / 6) + 8`. Items 0-5 sit in bits 0-8 as before; **items 6-11 sit in bits 9-17**. The largest word is 511 + 511 x 512 = 262,143 |
| 14..37 | floor item i = slot - 14: kind + 1 in bits 0-5, x in bits 6-9, y in bits 10-13, turned in bit 14 | unchanged. Caps up to 24 use slots 34..37, which v1 already has |
| 38..39, 41 | block magic; day, rank, merit; XP | unchanged |
| 40 | `dr_last` in bits 0-15, `dr_best` in bits 16-25 | adds **`dr_lg` (the last dream game played, 0..3) in bits 26-27**, from the dream part. The largest word is 268,435,455 |
| 42 | 0 (reserved) | **per-game bests**, if D4 picks them: game 1 in bits 0-9, game 2 in bits 10-19, game 3 in bits 20-29. The largest word is 2^30 - 1 |
| 43..46 | 0 | 0 |
| 47 | `sum31` of slots 38..46 | unchanged (the formula already covers slots 40 and 42) |
| 48..62 | free for remixes | free for remixes |
| 63 | checksum of slots 0..37 | unchanged (the formula already covers bits 9-17 of slots 8..13) |

- Every value stays below 2^31, and no field crosses a slot.
- The furniture part owns slots 8..13. The dream part owns slot 40 bits 26-27 and slot 42. The two parts share no save bits.

### 2.5 The version check and the migration

**The version check** stays the slot-0 gate at :4024: `load(0) == HF_MAGIC + HF_VERSION`, with `HF_VERSION = 1`. After it the slot-63 checksum is checked (:4031).

**Migration from every older save is the identity decode.** These are the reasons:

- **Every earlier writer left the new bit ranges at zero.**
  - Waves 1-3 pack a wall item as `wall_k + wall_s * 16` (:3954). The largest value is 3 + 23 x 16 = 371, below 512, so bits 9-17 are 0.
  - `pack_ext` writes `dr_best` at most 1023 into bits 16-25 and leaves slot 42 at 0 (:3988-3995).
- So a wave 4 reader decodes a version-1 save into exactly the house that wave 3 decodes. There is nothing to convert.
- **The caps only grow.** `load_items` drops an item only when the cap is already reached (:4069, :4080), so no item in any older save is dropped.
- The beads, XP, rank, merit, dream night and best are decoded by unchanged code.

**Measured** on the committed wasm EH module:
- All 14 `homefire_*.txt` fixtures were loaded in today's cart and in the full wave 4 candidate: furniture B, three games and per-game bests.
- Each run then did START, SELECT into DESIGN and SELECT back out, which forces a save.
- Results:
  - On every fixture, the floor count, the wall count and every change to slots 0..47 were identical in the two carts. Beads and XP (slots 2-3) did not move, and the needs (slots 5-6) moved by the same amounts.
  - The extension blocks that today's cart rejects (badext, otherhome, morexp) are rejected the same way.
  - `ext_day4_clamp` is rewritten the same way.
- The `home` run on the new carts gives the same three FNVs, the same units and the same slot 63 at tick 3600 (2,040,682,318).
- The new-game words at tick 31 are the CART2 2.9 words in both carts: slot 0 = 1,212,547,073, 1 = 458,753, 2 = 60, 5 = 734,823,200, 6 = 103,300, 14 = 2, 15 = 67, 16 = 19,457 and 63 = 1,847,381,472.
- The fixture `homefire_w4_full.txt` holds 24 floor items and 9 walls. It goes through the same round trip in the wave 4 carts with **no change to slots 8..47**.

**The test that loads every older save version the harness has** is headless section 38 (section 7.2). It covers these saves:
- the version-1 saves without a block (waves 1-2: the `v1_*` fixtures);
- the version-1 saves with a block (wave 3: the `ext_*` fixtures and the deliberately bad-block variants);
- the new-game words;
- the 8-slot module view;
- the newer-version header (`HF_MAGIC + 2`).

It also runs the other direction: wave 4 saves are loaded into the frozen wave 3 and wave 2 carts.

### 2.6 Rollback: older builds and wave 4 saves

An older build masks the new bits (:4073-4075, :4013), so it loads a wave 4 save with `g_has_save == 1`. It then:
- keeps the first 20 floor items in 8x8, or the first N up to its own cap in the smaller rooms, and the first 6 walls in 8x8 (fewer in the smaller rooms);
- ignores slot 40's bits 26-27 and slot 42.

**Its next autosave writes the truncated house.** Measured on the wave 3 cart and the wave 2 fixture cart with `s24b_w9`, after the DESIGN round trip:
- slots 8..10 became 17, 66 and 99 (only the low halves remain);
- slots 34..37 became 0.

Those items and the beads paid for them are gone.

On the page this happens in two cases:
- **A tab opened before the deploy and left open.** Its wave 3 code autosaves every game hour into the shared saves key.
- **A player with a saved HOMEFIRE draft.** The page runs the draft, not the shipped cart (`app.js:847-849`), so that player sees neither change. Drafts and saves are both per origin, so the truncation needs a wave 4 save to meet the old code on the same origin: for example, the player presses Revert, plays wave 4, then undoes the revert back to their old text. Their old code then truncates the save.

A version bump would make this worse, not better (section 2.7). The plan documents the path in the guide and in the risks (section 11, R1). It is the cost of keeping older builds able to read the save at all.

### 2.7 Alternatives considered and rejected

- **`HF_VERSION` 2.**
  - Every older build would report "not readable": the old-draft case and an old tab that reloads.
  - Its title then offers NEW HOME, and A wipes slots 0..47 (`zero_save` :4016-4019).
  - It would also change the pinned line `const HF_VERSION: i64 = 1;` (CART2 2.11), the 2.9 new-game words and their three test copies.
  - The truncation above happens with or without a bump, so a bump adds total loss on top of it.
- **A layout-revision field in slot 4's spare bits.** Old readers mask slot 4 (:4040-4041), so the field is possible. It would prevent nothing: the loss happens in old code, which cannot read the field. It adds bytes and a pin.
- **Overflow walls in the extension block's slots 42..46.**
  - The whole block is discarded on any day, XP or checksum mismatch (:4006), and with it the house's walls.
  - Slot 42 is wanted for the dream's bests.
- **Option C** (8x8 up to 28 floor items, in the upper bits of slots 14..37). It is more than "a little" and changes the contract arrays and both test decoders. It measured +402 source bytes. Kept as a later step (D1).

### 2.8 Cost per tick and per edit

Measured; section 5 has the tables.

- **Per tick.**
  - `draw_objects` does a depth tent and a `spr` for every object item (:2921-2932). `draw_flats` does a `spr` per rug (:2621-2628). `held_gain` calls `kind_placed`, which loops over the items (:4181-4184, :3045-3052).
  - Four more items cost about 1,000 units per tick in idle DESIGN on the measured layout (24,874 to 25,859). Three more walls cost 367 units (25,859 to 26,226); walls are drawn per segment (:2609-2619).
- **Per decision.** `wick_decide` loops over the items (:2337-2352).
- **Per edit** (native units, at 20 then 24 items, all under the 250k peak target):
  - picking up an item: 105k to 123k;
  - the reach check while moving it: 131k to 144k;
  - placing it and saving: 118k to 137k.
- **`@entry`:** 29,134 to 29,884 units (the wall loops). The limit is 2,000,000.

---

## 3. The dream rotation

### 3.1 How the dream works today

**When it opens** (`dream_ready` :4981-4984). All of these must hold:
- Wick is asleep in bed or on a night floor-nap;
- `DREAM_ON` is set and he is not a coal;
- the time is 20:00 to 05:00;
- he has slept for `DREAM_AFTER` game minutes;
- this night's dream has not been used (`dr_last != dream_night()`, :4979).

It opens by itself if the player pressed a button in the last `DREAM_SEEN` ticks; otherwise A on Wick or the bed opens it.

**The round.**
- **Phases** (`tick_dream` :5004-5016): eyelids, title card (`DREAM_WAIT` ticks), play, result, eyelids.
- **Length:** `DREAM_TICKS` (1800 ticks, 30 s).
- **Play** (`dream_play` :5018-5044): LEFT/RIGHT walk, A hops, B wakes.
  - Stars fall at a rate that ramps over the round (:5035-5039). One in 12 is a big star worth 5 points.
  - A sheep crosses; clearing it gives +2 points, and being caught gives a stun (:5083-5098).
- **The slip rule** (:5021-5024): a B in the first second with 0 points does not spend the night.

**The reward** (`dream_end` :5100-5112):
- Beads: `min(40, max(1, pts x MOOD_PCT / 200))`.
- XP: pts / 5, plus 5 for a new best.
- Both are doubled on a STARFALL night (`g_ev & 2`).
- The result saves.

**The globals are generic.** They are `dr_*`, an 8-entry pool `st_*`, `sp_*` and `fx_*` (:482-508). The phases, the reward and the save know nothing about stars. Only the card text, `dream_play`'s body and `dream_things`/`dream_wick` are specific to the game.

### 3.2 Changes to the shell


1. **Game ids, pinned now** (they are save data):
   - 0 stars (today's game, unchanged);
   - 1 counting sheep;
   - 2 fireflies;
   - 3 pillow pile.
   The ids stay fixed whatever order the games land in. A build that ships only some games leaves the others' ids unused.
2. **New globals:**
   - `dr_game` (0..3, the game tonight; **added to the 2.8 contract** so tests can read the pick);
   - `dr_lg` (the last game played, saved);
   - `dr_pn` (the night `dr_game` was picked for; not saved; starts at -1);
   - `dr_y` (fireflies);
   - `dr_bg: i64[4]` (per-game bests, if D4 picks them).
3. **Round length.**
   - `DREAM_TICKS` stays the stars round (1800). The tests pin the stars round ending at t2068 (CART2 5.1 s30).
   - The new tunable `DREAM_GAME_TICKS = 1200` (20 s) is the round of the other three games.
   - `fn dr_len() -> i64 { return dr_game == 0 ? DREAM_TICKS : DREAM_GAME_TICKS; }` feeds `dream_open` (:4988), the slip rule (:5023) and the timer bar (:5173).
   - The stars ramp keeps reading `DREAM_TICKS`.
4. **Dispatch.**
   - `dream_play` keeps the B/timer/slip/end block and the `fx_t` countdown, then calls `st_play()` (today's body) or the game's own `*_play()`.
   - `draw_dream` calls `dream_things()` plus `dream_wick(px, py)` for stars, or the game's `*_draw()`.
   - `dream_wick` takes x and y.
   - The new games' catch ring is drawn once by `draw_dream`.
5. **Cards.**
   - `dr_rules()` prints the game's three rule lines on the title card, replacing :5182-5184.
   - The result card's `SHEEP n` (:5193) becomes the game's own count word: `SHEEP`, `FLIES` or `PILLOWS`.
   - The card's BEST shows this game's best.
6. **Kept unchanged:** the opening rule, the phases, the slip rule, the STARFALL x2, the reward formula, `DREAM_ON`, the jingles and the music. The dream keeps the night tune (MK user pick), and the music code is not touched.

### 3.3 Which game plays tonight

```ember
const DR_ORDER: i64[12] = [1, 0, 2, 3, 1, 2, 3, 0, 1, 2, 0, 3];
fn dream_pick() -> i64 {
  let n: i64 = dream_night();
  let g: i64 = DR_ORDER[n % 12];
  return dr_last != 0 && g == dr_lg ? DR_ORDER[(n + 1) % 12] : g;
}
// in dream_open: if (dr_pn != dream_night()) { dr_pn = dream_night(); dr_game = dream_pick(); }
```

**Properties of the table:**
- Each game appears 3 times in 12 nights.
- No game appears twice within any three nights in a row, cyclically (checked).
- A new home sees all four games on nights 1-4: stars, fireflies, pillows, sheep.
- If tonight's game is the one played last, the next night's entry is used. That entry always differs, so a played game never repeats however many nights are skipped.
- There is no `rnd()` in the pick, so tests reach every game by the night number alone.
- Night 1 (MK's dream scene at t10650) and night 7 (the `v1_day7_h22` fixture of CART2 s29/s30) both land on stars. The existing pins therefore hold.
- **A build with only some games** uses a short table that still puts stars on nights 1 and 7:
  - stars and pillows: `[3, 0]`;
  - plus fireflies: `[3, 0, 2]`;
  - all four: the table above.

**Sticky pick.** `dr_pn` keeps tonight's game if the round is reopened after a slip; this was verified on nights 7 and 3. A reload in the middle of the night picks again; that happens rarely and does no harm.

**Accepted quirk.**
- `dr_lg` 0 means either "stars" or "nothing played yet".
- So on a home whose only dream so far was a declined stars card, stars nights are replaced by the next night's game until another game is played.
- Fixing it would mean storing the id + 1 in 3 bits. That changes the slot 40 and 47 words pinned by CART2 s30 for the stars round. The plan keeps the quirk.

### 3.4 The games

All four games share the B-to-wake rule, the slip rule, the reward formula and the STARFALL x2. Coordinates are screen pixels; speeds are in 1/16 px per tick. The rules below are as prototyped; numbers are tuning defaults.

**Game 0, stars** (unchanged; :5018-5098):
- LEFT/RIGHT walk at 1.5 px per tick; A hops.
- Catch falling stars for 1 point, or 5 for a big star.
- Hop the sheep for +2. Getting caught by the sheep stuns Wick.
- 30 s.

**Game 1, counting sheep:**
- Sheep trot in from the left toward a fence at x 82-92. Their speed rises over the round from 12 to 27.
- They arrive 20-94 ticks apart; one gap in four is short, so pairs come.
- **A** leaps the front-most trotting sheep:
  - nose 2-8 px before the fence, at the AMBER mark: a **perfect leap**, 3 points, a GLOW ring and a chime;
  - 0-12 px: 1 point;
  - 13-24 px: the sheep trips and dozes (Zzz) with a low two-note sound;
  - farther than 24 px: A does nothing.
- A sheep nobody leaps bumps the fence and dozes.
- One sheep in 8 is golden (palette FROST to GLOW, MIST to AMBER) and counts double.
- Wick stands right of the fence with the count above him. The result card says `SHEEP n`.
- It reuses `S_D_SHEEP0/1` and the stars game's hop, chime and stun tones.

**Game 2, fireflies:**
- Wick floats anywhere with the d-pad at 1.25 px per tick, bobbing 1 px.
- Six fireflies drift in one of 9 headings at 6 per axis. They turn at the edges and change heading at random (1 in 48 per tick).
- Each blinks on its own phase: lit 48 of every 112 ticks.
- **A** swings the jar: a 12-tick swing with a whoosh, 900 to 500 Hz. On the swing's first tick every **lit** fly within 10 px of the jar is caught:
  - 1 point each, one chime per swing, and a GLOW ring;
  - every 10th fly caught gives 5 more points and plays jingle 0, which the music ducking softens the music under.
- Caught flies reappear elsewhere.
- The result card says `FLIES n`. This is the only game with 2D movement, and it ties in with the cart's firefly event.

**Game 3, pillow pile:**
- A pillow slides across the sky at y 30, turning at the sides. Its speed is `min(16 + 2 x pillows, 44)`.
- **A** drops it. It falls (y = 30 + t^2/8) onto the pile Wick sleeps on:
  - within 3 px of the top pillow: it **snuggles** in, exactly on top, for 3 points and a GLOW ring;
  - within 11 px: it stays where it fell, for 1 point, and the pile leans;
  - otherwise it tumbles off, drifting away from the pile and behind it as it falls, followed by a 24-tick lock after it lands (A does nothing meanwhile).
- The pile sinks after 8 pillows, and Wick always sleeps on top (`S_WICK_SLEEP` with `S_I_ZZZ`).
- An AMBER line marks where the pillow will land. The moon (rows 10 to 26, a crescent 17 px across) sits above the sliding pillow, whose top row is 30, so the two never touch and the moon stays clear of the HUD bar. An earlier 11 px moon reached row 32 and ran into the pillow.
- The result card says `PILLOWS n`.

**No new sprite slots.** 58 of the 60 allowed stay used, and slots 55..60 stay free for creators (CART2 2.12).

**Calibration** (a scripted calibration bot; 8 seeds per game; "sharp" means a timing error of up to 3 ticks, "sleepy" up to 8; these are model players):

| Game | Round | Sharp mean | Sleepy mean | Rough ceiling |
|---|---|---|---|---|
| Stars | 30 s | 49.1 | 47.1 | about 86 |
| Counting sheep | 20 s | 52.3 | 37.5 | about 74 |
| Fireflies | 20 s | 48.6 | 38.6 | n/a |
| Pillow pile | 20 s | 43.9 | 22.0 | about 69 |

At STEADY mood a sharp night pays about 22-26 beads and 9-10 XP, so the new games pay what stars pays. The bead cap of 40 is reached at 80 points, or 64 at BRIGHT. The user's play-test may re-tune constants only (CART2 8.G.8).

### 3.5 Rewards and bests

- The reward is unchanged (:5100-5112) and shared by all four games.
- **D4 default: per-game bests.**
  - `dr_best` stays the **stars** best, which is its meaning for every existing save.
  - `dr_bg[1..3]` are the other games' bests, saved in slot 42.
  - `ext_used()` (:3980) also checks `dr_bg`.
  - The cart grows by 496 bytes (measured: 189,649 to 190,145).
  - Without per-game bests, one shared best would mean a stars veteran rarely sees NEW BEST in a 20-second game, and a new game's first good round says NEW BEST only if it beats stars.
- `dream_end` sets `dr_lg = dr_game` only when the night was spent (`dr_last == dream_night()`), so a slip does not count as played.

### 3.6 Saves

- Slot 40 gains `dr_lg` in bits 26-27; slot 42 holds the bests (section 2.4).
- `load_ext` reads them.
- `new_home` (:5256) and the `load_ext` defaults (:4002) reset them.
- **Old saves:** `dr_lg` reads 0, meaning stars, which is right because stars was the only game. The bests read 0.
- **Rollback:**
  - wave 3 masks slot 40 with `& 65535` and `& 1023` (:4012-4013), and it never reads slot 42;
  - `sum31` covers slots 38..46, so the block still verifies;
  - the next older save drops only the rotation memory and the new games' bests.
- The C1 stars round still writes byte-identical saves. Measured slots 38-41 = 1213726721 8 1310727 1363 and slot 47 = 1826802509, the CART2 s30 values, with identical frames at t214-t2171.
- `HX_MAGIC` is unchanged.

### 3.7 The looks: 2-3 rendered options per game, picked by eye

**How the options are made.**
- Each new game is rendered in each candidate look from a scratch copy of the cart.
- The calibration bot plays each one on the night 7 fixture, with the game forced. That fixture is a STARFALL night, so the X2 badge shows; one extra column uses night 3 without STARFALL.
- Frames are taken at the title card, early play, mid play and the result card.
- They are drawn at 3x on one labelled sheet per game: rows are options, columns are moments.
- One more sheet shows the shared choices.
- Each sheet is sent with SendUserFile, and the user picks.
- A game is committed only after its look is picked.
- The frame checks are the CART2 4.G.9 frame rules:
  - text inside its box;
  - outlines readable on NIGHT;
  - nothing in a non-star game reads as a falling star.
- Byte costs below are estimates and are measured when the options are rendered.

**Pillow pile:**
- **P1, as prototyped.** Flat MIST slabs, 21x6, with a FROST top line and 1 px gaps; a SLATE aim line. +0 bytes.
- **P2, plump** (recommended). Rounded ends (corner pixels left out), a FOG seam under the top line and a STEEL shadow row; pillows alternate MIST and FOG. About +250.
- **P3, patchwork.** Each pillow gets one of four cloth colours by its index (MIST, FOG, TIDE, CINDER trim), with a small check patch in the middle, so the pile reads as a quilt stack. About +350.

**Fireflies:**
- **F1, as prototyped.** A lit fly is a GLOW core, an AMBER plus-shaped cross and a DUSK halo; an unlit fly is one SLATE pixel; the jar is a MIST 5x6 outline that fills AMBER.
  - Problem seen in `frames/game2.png`: the AMBER cross is the stars game's star, and it sits next to the star icon in the HUD, so the two games read alike. The unlit flies are nearly invisible.
  - +0 bytes.
- **F2, soft glow** (recommended). A lit fly is a 2x2 GLOW body with a halo that pulses between radius 2 and 3 (DUSK), and no cross. An unlit fly is a STEEL pixel with FOG wing pixels on each side. The jar is rounded MIST with a FROST lid, and its fill height shows the flies held toward the next bonus. The HUD shows a firefly icon. About +300.
- **F3, meadow.** F2's flies with a 1-pixel DUSK trail, and for this game only a meadow ground of SLATE grass blades instead of the hills. About +450.

**Counting sheep:**
- **S1, as prototyped** (recommended). A STEEL post fence with FOG rails and a 5x1 AMBER mark on the ground; golden sheep by palette; the count above Wick. +0 bytes.
- **S2, stile and sign.** A stile in wood colours (CINDER posts, EMBER top rail); the count on a small FOG signboard; the perfect zone is a GLOW dash that brightens while a sheep's nose is in it. About +300.
- **S3, arc guide.** S1 plus a dotted DUSK arc over the fence showing the leap path, FROST puffs at take-off, and a SPARK blink on golden sheep. About +350.

**Shared:**
- **H1** keeps the star icon in the HUD for every game.
- **H2** (recommended) gives each game its own HUD icon: star, sheep head, firefly dot or pillow. About +150.
- **B1** (recommended) shares the dream backdrop of moon, clouds and hills (:5120-5133).
- **B2** gives each game its own ground: hills, a meadow, or a cloud bank. About +600 for three.

---

## 4. Size budget

Size is measured on compiled output, not source bytes (CART2 2.12): at most 45,000 code ops and 40,000 literal bytes (`ec_stat(14)` and `ec_stat(15)`). Comments and blank lines are free, and the core's source cap is 1 MiB. The plan's earlier byte tables are superseded.

- Wave 4 adds code and sprite-free drawing, no literals of note, and it is measured and recorded in CART2 11.4 (ops, literal bytes, compile time).
- Compile time is the binding limit (section 5.1), as CART2 2.12 says.
- The prototypes cost, in source bytes, furniture +149, pillows and fireflies about +5,100, sheep about +2,400, per-game bests +496, and the picked looks about +1,000. Source bytes are information only.

---

## 5. Time against CART2 2.12

**Conditions.** I measured on the committed `web/console` modules: wasm EH `ember_console.js` and wasm2js `ember_console_js.js`.
- Node 20.18.1 and 26.5.0 (nvm).
- A bench that interleaves the configurations and keeps the minimum over rounds.
- **The machine was shared and loaded.** Read the absolute numbers as loaded-machine figures. Units are exact. The deltas between interleaved configurations are the meaningful part.

### 5.1 Load and compile

**Method:** `ec_load` FORCE_COLD, then an identical hot swap after 30 ticks. Each figure is the minimum of 7 interleaved rounds, in ms, shown as cold / swap.

| Module, node | Today | + furniture | + furniture, 2 games | + furniture, 3 games | + furniture, 3 games, bests | Change from today | CART2 2.12 row |
|---|---|---|---|---|---|---|---|
| wasm EH, node 26 | 63.6 / 62.0 | 61.6 / 61.8 | 63.8 / 63.8 | 65.4 / 65.9 | 66.8 / 66.3 | +3.2 / +4.3 | 100: met |
| wasm EH, node 20 | 156.2 / 151.5 | 153.3 / 151.3 | 160.8 / 162.2 | 162.6 / 162.8 | 165.7 / 163.4 | +9.5 / +11.9 | 100: already missed by today's cart (MK 2.5 measured 142-147); there the row is information and the change is what is gated |
| wasm2js, node 26 | 169.6 / 171.9 | 167.5 / 167.8 | 174.2 / 176.5 | 179.9 / 179.0 | 180.4 / 178.6 | +10.8 / +6.7 | 350: met |
| wasm2js, node 20 | 277.5 / 283.4 | 280.8 / 280.4 | 289.0 / 285.9 | 293.3 / 293.9 | 295.2 / 291.0 | +17.7 / +7.6 | 350: met (84%) |

- **The slope.** On wasm2js under node 20, a load costs about 2.2 ms per 1,000 source bytes. With music and the looks, wave 4 lands near 300 ms on this loaded machine; MK's quieter run of today's cart was 255-263 ms, so roughly 285 ms when quiet.
- **The ceiling.** That leaves about 50-65 ms of headroom, roughly 20-30 KB more source. **Under the user's size ruling, compile time is what caps HOMEFIRE: at about 215-230 KB of source on the wasm2js node 20 row.** This is worth knowing before later waves.
- **The proposed gate**, in the style of MK 2.5:
  - the absolute rows wherever today's cart meets them;
  - where today's cart already misses (wasm EH under node 20), the change against the pre-wave-4 cart must stay at or below 20 ms, printed with its load average;
  - a miss is re-run once on a quiet machine.
- The editor's rows in CART2 2.14 also scale with the cart's size: lexing, the symbol index, find, and the history record at "about 180 KB". The `ide_logic_test.cjs` timing lines are re-run on the final cart and recorded. The history-record row's size wording becomes "about 195 KB".

### 5.2 Per tick

Units are averaged over the measured window (peak in brackets). Times are ms per tick (loaded machine).

| Scene | Units, average (peak) | wasm EH, node 20 | wasm2js, node 20 |
|---|---|---|---|
| `home`, ticks 1-1300, today's cart | 19,516 (57,791) | 0.350 | 3.923 |
| `home`, three-game candidate (`fd4`) | 19,517 (58,212) | 0.360 | 3.938 |
| dream: stars, today's cart, ticks 300-1460 | 8,695 (9,285) | 0.121 | 1.499 |
| dream: stars, bot | 9,561 (12,050) | 0.129 | 1.481 |
| dream: counting sheep, bot | 10,759 (11,149) | 0.126 | 1.676 |
| dream: fireflies, bot | 11,653 (14,544) | 0.169 | 2.025 |
| dream: pillow pile, bot | 6,727 (7,123) | 0.114 | 1.314 |
| full 8x8, idle DESIGN, 20 items (today) | 24,874 | 0.601 (run 2: 0.919) | 7.038 |
| full 8x8, idle DESIGN, 24 items (`f`) | 25,859 | 0.617 (run 2: 0.956) | 6.741 |
| full 8x8, idle DESIGN, 24 items and 9 walls | 26,226 | run 2: 0.975 | 7.047 |
| full 8x8, LIVE day, 20 items (today) | 28,562 (116,636) | 0.685 (run 2: 0.996) | 7.105 |
| full 8x8, LIVE day, 24 items | 31,675 (109,599) | 0.806 (run 2: 1.270) | 7.514 |

- **`home` (the gate row) is unchanged.** Its code path is the same, and its avg units, FNVs and saves are identical.
- **Every dream game costs less than a room tick**, at 34-60% of `home`'s units.
- The worst dream peak is fireflies at 14,544 units, against `home`'s 57,791.
- **A full 8x8 house.** The added items cost what section 2.8 says. Scaled to MK's node 20 reference (`home` at 0.343 ms on wasm EH and 3.27 ms on wasm2js):
  - wasm EH: a full house at the new cap is about 0.6-0.8 ms per tick, inside the 1.0 ms row;
  - wasm2js: about 5.9-6.3 ms, but **today's 20-item house is already about 5.9 ms**, over the 4.0 ms row;
  - the row is defined on `home`, so the gate passes;
  - the overrun is limited to the fallback module, which loads only when the wasm EH module fails or with `/#js` (`app.js:1372-1379`).
  - The plan adds a "full house" information row (section 6) and leaves the cut to the user (D8).
- **Native units against CART2 2.12:**
  - `home` peak 58,292 against the 250,000 target and the 500,000 gate;
  - `home` mean 19,203 against 40,000;
  - edit ticks at most 144k against 250k;
  - `@entry` at most 29,986 against 2,000,000.

---

## 6. Spec and doc changes

Each change is written in the commit that makes it true (section 9).

| Where | Now | Wave 4 |
|---|---|---|
| CART2 2.8 (:409-410) | `wall_n` 0..6; `wall_k`, `wall_s` are `i64[6]` | `wall_n` 0..12; `i64[12]` |
| CART2 2.8 (:420-421) | `dr_ph`, `dr_pts`, `dr_play`, `dr_deep`; `dr_best`, `dr_last` | add `dr_game` (0..3: 0 stars, 1 counting sheep, 2 fireflies, 3 pillow pile); `dr_best` becomes "the stars best"; add `dr_bg` (`i64[4]`, the other games' bests, index 1..3; only with D4) |
| CART2 2.9 (:523) | slots 8..13 hold one wall each | two 9-bit wall items per slot (section 2.4); a sentence on why there is no bump (old writers left bits 9-17 at 0; old readers mask them) |
| CART2 2.9 (:546) | "the house capacity (`HOUSE_CAP`)" | "the house capacity (`min(HOUSE_CAP, 24)`; walls `min(WALL_CAP, 12)`)" |
| CART2 2.9.1 (:579-581, :586) | slot 40 holds `dr_last` and `dr_best`; slot 42 is 0; `ext_used()` | slot 40 bits 26-27 hold `dr_lg`; slot 42 holds the bests; `ext_used()` includes `dr_bg` |
| CART2 2.10 (:661-662) | caps 8/12/16/20 and 2/3/4/6 | 10/15/20/24 and 3/5/7/9 |
| CART2 2.11 (:708) | `DREAM_TICKS` 1800, the dream round | `DREAM_TICKS` is the stars round; add `DREAM_GAME_TICKS` 1200 (the other games) and `DR_ORDER` (the 12-night table) |
| CART2 2.12 | the compiled-size row (45,000 ops, 40,000 literal bytes) | unchanged; add an information row "full 8x8 house at its cap, LIVE day and idle DESIGN, ms per tick on both modules (the wave 4 bench)"; record the wave 4 size, loads and ticks |
| CART2 2.14 history row | "about 180 KB" | "about 195 KB"; re-run the node timing lines |
| CART2 4.G.9 (:1833) | the greps count 31 contract names and 8 arrays, with `wall_k\|wall_s): i64\[6\]` | the regex uses `i64\[12\]` and adds `dr_game` (count 32) and `dr_bg: i64\[4\]` (count 9); the frames list adds each game's card, play and result, and a full 8x8 at 24 items with 9 walls |
| CART2 5.1 | sections up to 32 for HOMEFIRE | add s38 and s39 (section 7.2; s37 is the compiled-size section); change `decode_save` and the s31 swap pin |
| CART2 5.3 | the ABI decoder reads 6 walls | it reads 12 walls (two halves) |
| CART2 5.6 | the play test on port 8766 | the wave 4 items on a separate port (section 7.6) |
| CART2 8.G.2 (f) (:2891) | "`HOUSE_CAP` at 8x8 drops to 16" | "drops to 20" |
| CART2 11.4 (new) | none | wave 4 revision log: sizes, loads, ticks, picks |
| MK 2.5, voices row | scene scripts for the game scenes | adds the three dream games' scene scripts (section 7.4) |
| Guide `docs/guide/40-console/00-ember-pocket.md` :748 | row "8..13 wall items" | "8..13: wall items, two per slot (bits 0-8 and 9-17)"; :750 gains slot 40's dream game and slot 42's bests |
| Guide :755-757 | "Bump `HF_VERSION` when you change what slots 1..37 mean (a new field, a wider bit range)" | "Bump it when an older build would **misread** the words. A field added in bits that older builds write as 0 and mask on read, like wave 4's extra wall items, needs no bump: old saves load as they are, and an older build drops only what it cannot hold." |
| Guide :689-694 | the nights paragraph names `DREAM_TICKS` | four dreams take turns, by `DR_ORDER`; `DREAM_TICKS` (stars) and `DREAM_GAME_TICKS` |
| Cart header (:1-18) and the tuning block | none | one line on the dream games and `DR_ORDER`; the caps comment |

---

## 7. Tests and gates

These follow CART2 4.G.8, 4.G.9, 5.1, 5.3 and 5.6.

### 7.1 The iteration loop

Run it on each candidate.

- `CR` is a native `console_run` built out of tree: `cmake -S . -B <dir> -G Ninja -DCMAKE_BUILD_TYPE=Release`, then `ninja console_run console_headless_test`.

Steps, each on the candidate cart:
1. Compile: `console_run <cart> --ticks 1 --quiet` prints `load rc=0`, no records, `entry_units <= 2,000,000`.
2. `home`: `--input home --quiet --dump "31,850,3600"` gives the CART2 2.6 checks, the new-game words at tick 31, slot 17 == 2116 at 850 and the golden FNVs.
3. The life runs, `survive` and `starve` (CART2 4.G.8 steps 3-4), unchanged: the starter hut, which nothing in wave 4 touches.
4. Saves both ways: every fixture loaded in the new cart and in the frozen old carts, then START at 30 and SELECT at 60 and 90 (DESIGN in and out), comparing `g_has_save`, `g_house`, `ob_n`, `wall_n`, `g_rank`, `dr_best` and `dr_last`, and slots 0..47.
5. Each dream game on its own night (`nightfix(n)`: `homefire_v1_day7_h22` with the day set to n and slot 63 recomputed; `DR_ORDER` puts sheep on 4, fireflies on 2, pillows on 3 and stars on 7), A at 268 starting play.
6. Hot swap: an identical swap keeps everything; the wave 3 cart swapped to the wave 4 cart takes the layout-reload path and keeps the block (s31).
7. Timing, information only on a shared machine: the music bench and the wave 4 bench on both web modules under node 20 and 26.


Also play each new game as a player would, through the frames and on the page. Each game must be fun and readable at 160x144, not only correct.

### 7.2 Headless sections

These are additions to `console/tests/console_headless_test.cpp`, gated per cart as in CART2 2.7. Each starts from cleared slots with seed 0xC0FFEE.

- Sections 36 (music) and 37 (compiled size) are taken, so the furniture section is 38 and the dream section 39.
- New fixtures:
  - `homefire_wave3.ember`: the cart after the music commit, frozen in commit W4.1;
  - `homefire_w4_full.txt`: an 8x8 house with 24 floor items and 9 walls, day 9 at 15:00.
- `nightfix(n)` is computed in the test from `homefire_v1_day7_h22.txt`. That fixture has no block, so changing the day needs only a new slot 63.

**38. HOMEFIRE wave 4: furniture and saves in both directions**

- (a) **Every older save, new cart.** Each of the 14 `homefire_*.txt` fixtures loads with:
  - `g_has_save == 1`;
  - and these equal to what `homefire_wave3.ember` loads from the same words: `g_house`, `ob_n`, `wall_n`, every `ob_k/ob_x/ob_y/ob_r`, every `wall_k/wall_s`, `g_beads`, `g_xp`, `g_rank`, `g_merit` and `dr_best`/`dr_last` (`dr_last` read before START).

  Then START at 30, SELECT at 60 and SELECT at 90, which is a save. Slots 0..47 must equal the slots the wave 3 cart writes under the same input. *(Measured identical on all 14.)*
- (b) **New-game words and the version check.** These stay as they are:
  - s18's new-game words at tick 31;
  - s24 (b), slots 8..63 zero: `g_has_save == 0`;
  - s24 (c), `HF_MAGIC + 2`: `g_has_save == 0`.

  They pin that the gate is still version 1.
- (c) **Round trip.** `homefire_w4_full` loads with `ob_n == 24` and `wall_n == 9`. After DESIGN in and out, slots 8..47 are unchanged. *(Measured.)*
- (d) **New save, older carts.** `homefire_w4_full` loads in `homefire_wave3.ember` and `homefire_wave2.ember` with `g_has_save == 1`, `ob_n == 20` and `wall_n == 6`. The same input then writes slots 8..10 = 17, 66, 99 and 34..37 = 0: the rollback loss of section 2.6, pinned so a change to it is seen. *(Measured.)*
- (e) **Placing past the old caps.**
  - From `homefire_v1_day9_h15` (8x8, 20 items, 6 walls), a script buys and places a STOOL four times on chosen free tiles: `ob_n == 24`, and slots 34..37 are non-zero.
  - It then buys and places WINDOW, CLOCK and PAINTING on free segments: `wall_n == 9`, and bits 9-17 of slots 8..10 are non-zero.
  - Buying a 25th floor item toasts 28; buying a 10th wall item toasts 29.
  - The same run in the user's own 5x5 room stops at 10 and 3: `homefire_v1_day4_cot` with slot 2 set to 2,000 beads and slot 63 recomputed in the test. `buy_card` checks beads before the caps (:3451-3454), so the beads must be raised first.
  - A cold reload restores everything.
- (f) **Guard.** A copy with the caps line patched by text to `[10, 15, 20, 40]` and `[3, 5, 7, 20]` refuses the 25th floor item and the 13th wall with toasts 28 and 29. No tick traps. The top bar shows `/24`.
- (g) **Cost** (information). Over 500 idle DESIGN ticks on `homefire_w4_full`, print `ec_stat(1)` average and peak, and the peaks of the pick-up, move and place edit ticks. The peak must stay at or below 250,000.

**39. HOMEFIRE dream rotation**

- (a) **The pick.** For each n from 1 to 12, `nightfix(n)` with START at 30 opens the dream with `dr_game == DR_ORDER[n % 12]`. Night 7 opens at t213 (CART2 s29). The other nights' opening ticks are pinned when measured.
- (b) **No repeat.** For each n from 2 to 13 (every residue; at n = 1 the block would say `dr_last = 0`, and the rule never swaps), `nightfix(n)` with a valid block saying `dr_last = n - 1` and `dr_lg = DR_ORDER[n % 12]` (magic, day, XP and checksum all right) gives `dr_game == DR_ORDER[(n + 1) % 12]`.
- (c) **Sticky after a slip.** On nights 7 and 3: A at 268, then B at 280 (a slip), then A on the bed once the eyelids open. The dream reopens with the same `dr_game`, and the night is not spent.
- (d) **Each new game's scripted round**, on nights 4, 2 and 3, with A on a fixed rhythm from t268:
  - the round ends at t1468;
  - points, the game's count, beads and XP are pinned at commit time;
  - slots 38..41, 42 and 47 hold `dr_last = n`, `dr_lg` = the game and that game's best;
  - the dream is not offered again that night, from the saved words or the live state.
- (e) **Stars unchanged.** s29 and s30 pass unchanged, including the slot words and the frames they pin.
- (f) **Rollback.** The saves from (d) load in `homefire_wave3.ember` with `g_has_save == 1` and the same `dr_best` and `dr_last`. Its next save clears slot 40 bits 26-27 and slot 42, and nothing else in 38..47 changes except slot 47.
- (g) **`DREAM_ON` 0** (patched copy): on nights 1-4 no dream opens in 3,000 ticks.
- (h) **Old saves.** `ext_day4` (best 40, last 3) loads with `dr_lg == 0` and every `dr_bg` 0.

**Changes to existing code:**
- `SaveView` and `decode_save` (`console_headless_test.cpp:195-223`) read 12 walls from both halves.
- The s31 pin (`console_headless_test.cpp:2753`, "kept 189, added 34, reset 0") is re-measured by every commit that changes globals:
  - music first;
  - furniture: `wall_k` and `wall_s` reset, so reset 2, and the swap takes the layout-reload path with toast 20 `HOUSE RELOADED FROM SAVE`; the block still comes back;
  - dream: `dr_game`, `dr_lg`, `dr_pn`, `dr_y` and `dr_bg` are added.

  The check that the block comes back stays. Under the layout-reload path Wick is reset, so the 19:00 autosave pins on that line (slots 38..41 = 1213726721 1703940 2621443 1350 and slot 47 = 324020922) may move too; the furniture commit re-measures them with the kept/added/reset numbers.
- The s32 fixture list (`:2137-2140`) gains `homefire_w4_full.txt`.

### 7.3 Node ABI test (CART2 5.3)

- `console_abi_test.cjs:98-102`: the decoder reads two 9-bit wall halves per slot.
- The `home` goldens, the new-game words, slot 17 == 2116 and the 64-slot round trip are unchanged; they were checked on the candidates.
- The ABI has no global reader, so it adds no dream checks. Its ms-per-tick information line is recorded.

### 7.4 Voice gate (MK 2.5 voices row)

- The new games' sounds:
  - pillow pile: `voice(1, 4)` drop, `voice(2, 5)` land, `voice(4, 5)` tumble;
  - fireflies: `voice(4, 3)` swing, `voice(2, 6)` chime, `jingle(0)` every 10th fly;
  - counting sheep: `voice(1, 4)`, `voice(2, 6)`, `voice(2, 5)`.
- All of them play under the night tune.
- `console_run --audio` dumps three scene scripts: `nightfix(2/3/4)`, START, then A on a fixed rhythm through the round.
- `audio_test.cjs --voices` runs on those dumps at K = 1, 2 and 4.
- **Pass:** no `C<-M` steal, or the commit records the by-ear decision, as MK 2.5 requires of the game commits.

### 7.5 The life runs

- `survive` and `starve` are unchanged: the starter hut, which no wave 4 code reaches. They must pass as in CART2 4.G.9.
- **The 20-minute run** (CART2 4.G.9) adds a wave 4 script:
  - from `homefire_w4_full` at 15:00, four game days;
  - DESIGN edits that sell and re-buy up to the cap, and move a wall item between halves;
  - every night's dream played with A rhythms; the nights are chosen so all four games come up;
  - **pass:** no trap, `max_units <= 400,000`, and every night's `dr_game` follows the table.
- **The typical-player run** (information) also records `ob_n`, `wall_n` and whether a cap was hit on days 7 and 14.

### 7.6 The page play check

- Serve `web/console` on a free port that no one is using. That gives a separate origin, so the user's game tab and its saves are untouched.
- Use a **background** Browser pane tab. Never bring a new Ember Pocket tab to the front over the user's game. If a check must be watched, say so first.
- Saves are injected on that origin through `localStorage['ember-pocket:v1:saves:homefire']` (64 words, CART2 5.6 item 7), followed by a reload of that tab.
- The test origin has no HOMEFIRE draft, so it runs the shipped cart; a draft would win (`app.js:847-849`).

The checks:
1. **8x8 at the cap** (`homefire_w4_full`):
   - the title shows the 24-item room; CONTINUE;
   - DESIGN shows `ITEMS 24/24`;
   - buying refuses with `HOUSE IS FULL`, and a WINDOW with `WALLS ARE FULL`;
   - sell an item and place one again;
   - reload: all 24 items and 9 walls come back.
2. **The user's real room** (`homefire_v1_day4_cot`, 7 floor items, 2 walls): loads unchanged; place items past that room's old cap.
3. **The dream on nights 2, 3, 4 and 7:**
   - each game's title card, play with the keys, result card and beads;
   - the next night offers a different game;
   - the night tune keeps playing, and jingles duck as the music code does.
4. **`/#js` fallback:** record the perf readout in a full 8x8 house and in each game.
5. **375 px mobile preset:** fireflies with the touch d-pad, including diagonals; pillows and sheep with A; nothing overflows on the cards. Reset the viewport afterwards.
6. CART2 5.6 items 1, 5 and 7 again, as regressions.

### 7.7 Done when (wave 4)

**Before each cart commit** (on the candidate cart):
- [ ] Compile: `load rc=0`, no records, `entry_units <= 2,000,000`.
- [ ] `home`: every CART2 2.6 check; the goldens c2aa980c, 421b3331 and 717ee4b0 unchanged; the 2.9 new-game words.
- [ ] `survive` and `starve` pass.
- [ ] Headless s38 and s39 (or the part this commit owns) and every older section pass on native, wasm EH and wasm2js (`tools/build_console_web.sh`, and `--fallback`), with the s31 pin re-measured.
- [ ] The ABI test passes on both modules.
- [ ] `check_console_web.sh` passes; its wall time is recorded against MK's 6-minute ceiling.
- [ ] Load (section 5.1 gate):
  - EH node 26 cold and swap at most 100 ms;
  - wasm2js at most 350 ms on both nodes;
  - EH node 20 within 20 ms of the pre-wave-4 cart;
  - MK case d and case e limits.
- [ ] Ticks: wasm EH `home` mean at most 1.0 ms and wasm2js at most 4.0 ms (worst at most 100); the full-house and dream information rows recorded.
- [ ] Voice gate passes or the decision is recorded (dream commits).
- [ ] Limits:
  - size within the 2.12 row in force;
  - ASCII only and no CR;
  - the 2.11 pinned lines each appear exactly once;
  - the 4.G.9 contract greps print 32 and 9 (or 31 and 8 before the dream shell lands).
- [ ] Originality: the 4.G.9 greps print nothing. The new games use only generic ideas (counting sheep, fireflies in a jar, a pillow stack) and no names, characters or marks from other games.
- [ ] Frames reviewed:
  - each game's card (no overlap), play and result;
  - the full 8x8 at the cap, day and night;
  - the DESIGN bar `ITEMS 24/24`;
  - the picked looks match the user's choice.

**After the last commit:**
- [ ] The page play check (7.6) passes.
- [ ] CART2 11.4 records the sizes, loads, ticks and picks.
- [ ] `git status` shows only the files of section 9.

---

## 8. Commits in landing order

All commits are local; each push asks first, as does the deploy (CART2 11.2 item 5 approved only the first HOMEFIRE deploy). Each message records sizes and times.

0. **Prerequisite:** the HOMEFIRE music has landed.
1. **W4.0** `docs/planning: HOMEFIRE wave 4 plan`.
   - This document, with CART2 2.8, 2.10 and 2.11 pointing at it.
2. **W4.1** `console tests: freeze the pre-wave-4 HOMEFIRE as a fixture`.
   - Adds `console/tests/fixtures/homefire_wave3.ember`, the cart after the music commit.
   - Test-only; no check yet uses it.
3. **W4.2** `HOMEFIRE: more furniture per room`.
   - The cart: caps, guards, and the wall halves.
   - Tests: s38 and the decoders (headless and ABI), the s31 pin, `homefire_w4_full.txt`.
   - Spec: CART2 2.8, 2.9, 2.10, 4.G.9 and 8.G.2 (f).
   - Guide: the save table and the `HF_VERSION` paragraph.
   - The regenerated web modules.
4. **W4.3** `HOMEFIRE: the dream rotation (stars only)`.
   - The shell of 3.2 and 3.3, with the table `[0]` and the per-game bests.
   - s29 and s30 byte-identical; s39 (e), (g) and (h).
   - Spec: CART2 2.8, 2.9.1 and 2.11.
5. **Looks:** the picks of 3.7 are fixed; each game commit renders its frames.
6. **W4.4** `HOMEFIRE dream: the pillow pile`.
   - The game in its picked look; table `[3, 0]`.
   - s39 (a)-(d) and (f) for game 3; its voice-gate scene; the guide line.
7. **W4.5** `HOMEFIRE dream: fireflies`. Table `[3, 0, 2]`; the same checks for game 2.
8. **W4.6** `HOMEFIRE dream: counting sheep`. The 12-night table; the same checks for game 1. This is the last cart commit.
9. **W4.7** `docs: HOMEFIRE wave 4 results`.
   - CART2 2.12 measured rows, the 2.14 re-run and 11.4.
   - The guide's nights paragraph.
   - The page play check results.
10. **Deploy** to ember.segfault.site only with the user's OK.

---

## 10. Decisions for the user (each with a recommended default)

| # | Decision | Options | Recommended default |
|---|---|---|---|
| D1 | How much more furniture | **B:** floor 10/15/20/24, walls 3/5/7/9 (+149 bytes, wall halves). **A:** the same floor, walls 3/4/5/6 (+51 bytes, no test change, 8x8 walls stay 6). **C:** 8x8 floor 28 in the upper halves of slots 14..37 (+402 bytes, contract arrays change) | **B** (a little more everywhere, walls included) |
| D2 | Save version | Keep `HF_VERSION` 1: old saves load unchanged, older builds still read new saves and drop only what they cannot hold. Or bump to 2: older builds and old drafts see "not readable", and their NEW HOME wipes the save | **Keep 1** |
| D3 | Which new dream games | All three: a four-game rotation. Pillows and fireflies only. Pillows only | **All three** (most variety) |
| D4 | Best scores | Per game (slot 42, +496 bytes), or one shared best | **Per game** |
| D5 | Round length | New games 20 s and stars 30 s (as calibrated), or all 30 s | **20 s / 30 s** |
| D6 | How the game is chosen | **a:** the fixed 12-night table, no repeat of the last game played. **b:** a, but STARFALL nights always dream of stars (about +60 bytes). **c:** the player picks on the title card with LEFT/RIGHT (about +400 bytes) | **a** |
| D7 | The looks | One sheet per game (3.7) | **P2** plump pillows, **F2** soft-glow fireflies (F1 reads as stars), **S1** sheep as prototyped, **H2** an icon per game, **B1** the shared backdrop; final pick by eye |
| D8 | A full 8x8 house on the fallback module (wasm2js) is about 6 ms per tick against the 4.0 ms row, already at 20 items | Record it as an information row; or cut per CART2 8.G.2 (for example a room redrawn every second tick) | **Record only.** The wasm EH module, which the page loads first, stays under 1.0 ms |

**For your information.** A tab with a saved HOMEFIRE draft runs that draft, not the shipped cart (`app.js:847-849`). If you have edited HOMEFIRE in your own tab, that tab will show wave 4 only after Revert, which discards your edits to the cart, or after your edits are moved onto the new cart. A page notice ("the shipped cart changed since your draft") would be a separate page item; it is not part of this plan.

---

## 11. Risks and contingencies

| # | Risk | Mitigation or contingency |
|---|---|---|
| R1 | An older build (an old tab, or an old draft) autosaves a wave 4 save and drops the items and walls above its caps, along with the beads paid for them (measured, 2.6) | Pinned in s38 (d); documented in the guide; a version bump would turn it into total loss (2.7). No new build can undo it |
| R2 | Players with a draft never see wave 4 | Section 10 note; a possible page notice later |
| R3 | The `dr_lg` 0 quirk (3.3) | Accepted. The fix is id + 1 in 3 bits, with new s30 words |
| R4 | The bot is only a model; real players may find a game too hard or too easy | Constants only (CART2 8.G.8): `DREAM_GAME_TICKS`, speeds and windows in the tuning block; re-run 7.1 |
| R5 | Load time is the real ceiling (5.1): wasm2js node 20 near 85% of its row, and wasm EH node 20 over its row before this wave | Gate on the change; if a row is missed after one quiet re-run, drop counting sheep first, then the per-game bests |
| R6 | A full house on wasm EH at more than 1.0 ms on a quiet machine | 8x8 floor cap 24 to 22, or the CART2 8.G.2 cuts |
| R7 | A music start kills a dream sound (voice gate) | Move the game's voices, use `music_duck` around the tenth-fly jingle, or accept it by ear (MK 2.5) |
| R8 | The frozen fixture `homefire_wave3.ember` adds about 185 KB to the repo | Test-only; the same pattern as `homefire_wave2.ember` (159 KB) |
| R9 | A hot swap from wave 3 code shows `HOUSE RELOADED FROM SAVE` (wall arrays resized) | By design (CART2 2.8); s31 pins it |

---

## State of the boxes (checked 2026-12-26)

15 boxes of this plan are done, although they were never ticked: 09ccfa1f (more furniture), f53e0941, 4455b86f, b761681f, 34831f1b (dream games); console_headless_test.cpp:3897 sec_dream_rotation.

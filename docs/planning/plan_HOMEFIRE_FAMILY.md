# HOMEFIRE late game: neighbours, a partner and little embers

Status: F1 is built and released (11.1, 2026-12-11); F2 to F4 are proposed. Section 13 lists the decisions, each with a recommended default. D11 was decided by the user on 2026-12-12: a larger game gets a larger limit (CART2 2.12: a cart over 30,000 ops may take 130 ms on wasm EH and 450 ms on wasm2js).

**Baseline.**
- Branch `p4/homefire` at ff5f880: wave 4 and its review fixes.
- `console/carts/homefire.ember` is 194,522 bytes and 5,612 lines. It compiles to 34,911 code ops and 19,716 literal bytes, with 0 records (measured with `ec_stat(14)` and `ec_stat(15)`). CART2 11.4 records 34,860 ops for an earlier wave 4 commit; this plan uses the measured 34,911.
- Function names below are cited by name, not line number.

**Short names.**
- **CART2** is docs/planning/plan_CART2_LIFESIM.md.
- **RC** is docs/planning/plan_RETRO_CONSOLE.md.
- **MK** is docs/planning/plan_MUSIC_KIT.md.
- **W4** is docs/planning/plan_HOMEFIRE_WAVE4.md.
- **The guide** is docs/guide/40-console/00-ember-pocket.md.

**The request** (user):
> "plan some more late game stuff like finding a girlfriend and starting a family and such just like sims (and "woo hoo" if you catch my drift)"

**How this plan reads it.**
- Wick meets other embers, befriends one and courts them. The partner moves in, and they start a family of little embers who grow up.
- Needs, the home and progression are tied in.
- The intimate moment stays implied and all-ages. It has its own name in this game, not the Sims' word, and it is shown with hearts and a fade. Nothing is explicit.
- The names, characters and presentation are original (CART2 1.3). Nothing is taken from The Sims, Tamagotchi or any other game.

---

## 0. Summary

**What the player does.**
- From level 2, the door menu gets one new row: INVITE.
- A neighbour (GLIM, TAPER or STUB) walks in for a visit. The player taps them to CHAT, SHARE SNACK or SIT BY LAMP, and warmth grows.
- Close friends can be courted. A dear one moves in once the house is 7x7 and has a free bed.
- At night, beside a bed, the pair can FLICKER: hearts beside their flames, a fade, a card.
- After a WISH A SPARK, a little spark glows in the tin lamp the next morning. It grows into a kindling, then into a grown ember who stays home and helps.
- There are at most two little embers. There are no break-ups, no departures and no deaths.

**Cost.**
- The whole design is about 9,000 code ops in four waves. The ops row (45,000) has 10,089 left, so about 1,100 would remain afterwards.
- Compile time is the binding limit (section 10.2):
  - Wasm2js on node 20 has about 15 ms of headroom at the load measured here, which is about 2,000 ops. W4's quieter figure gives about 65 ms, which is about 9,000 ops.
  - **The whole design therefore needed a gate decision (D11)** before F2. The user decided it on 2026-12-12: a cart over 30,000 ops may take 450 ms on wasm2js and 130 ms on wasm EH (CART2 2.12), so the whole design fits on node 20 with about 45 ms to spare at this load.
  - Wave F1 (at most 2,000 ops) is estimated at +14 to +16 ms there. That is about 349-351 ms at this measurement's load, on the 350 row, and near 300 ms on W4's quiet figure. A 1,500-op F1 would keep room even at this load.
- Per tick, each extra ember costs about 1,000 units (home) to 1,750 units (a full 8x8 house).
- Up to 3 extra embers can be on screen. On a full 8x8 house that puts wasm EH under node 20 at about 1.0 ms per tick, at load 10 (section 10.3).

**Saves.**
- The family state is 121 bits in the extension words 43..46. Those words are zero while no family exists.
- All 16 HOMEFIRE save fixtures have 43..46 = 0 (measured), so every existing save loads unchanged and needs no migration.
- A wave 4 build that saves a family home erases the family (D1).

**Art.**
- No new sprite slot and no new kind by default: everything uses palette remaps of Wick's sprites, plus primitives.
- Three look directions for the neighbours, three spark containers, three child looks and three fades were rendered on the user's room and on a 7x7 house (section 8.2).

**First slice (F1).**
- One neighbour, one door row, and three verbs.
- Warmth is saved in one field of word 43.
- No live-in partner, no new sprite and no new kind.
- A target of 1,500-1,800 ops, capped at 2,000.
- Every existing golden is expected to stay as it is, because nothing in F1 runs until the player invites someone. The exception is possible re-pins of frames with the door menu open, which are unmeasured (section 3.2).

---

## 1. What was measured: the headroom

**Conditions.**
- Measured on the committed `web/console` modules: wasm EH `ember_console.js` and wasm2js `ember_console_js.js`.
- Node 26.5.0 and 20.18.1.
- The bench interleaves the configurations and keeps the minimum over rounds.
- The native units come from the headless runner built at HEAD.
- **The machine was shared and loaded.** Each row carries its 1-minute load. Units are exact. The absolute times are loaded-machine figures, for information only. The deltas between interleaved configurations are the meaningful part.

### 1.1 Size

| Measure | Today | CART2 2.12 limit | Left |
|---|---|---|---|
| Code ops (`ec_stat(14)`) | 34,911 | 45,000 | 10,089 |
| Literal bytes (`ec_stat(15)`) | 19,716 | 40,000 | 20,284 |
| Records | 0 | - | - |
| Entry units | 30,191 | 2,000,000 | - |

**What parts of the cart cost** (measured by stubbing them out):
- The text tables (`toast_text`, `verb_name`, `item_name`, `goal_text`, `lack_text`, `style_name`) cost 1,720 ops and 1,852 literal bytes. `toast_text` alone is 730 ops, about 12.8 ops per case.
- The sprites cost 464 ops and 14,322 literal bytes.
- A generic housemate engine (paths, decisions, depth draw, x-ray, for up to 4 embers) is 969 ops and 0 literal bytes (probe).
- The look prototypes of section 8.2 cost:
  - all three neighbour looks, all child looks and all sparks together: +828 ops;
  - with the three fades as well: +1,087 ops and +35 literal bytes.
  - One picked option of each is about a third of that.

### 1.2 Compile time (load)

**Method.**
- `ec_load` FORCE_COLD, then an identical hot swap.
- The minimum of 5 interleaved rounds, in ms, shown as cold / swap.
- Each padding step appends renamed copies of the dream code, at 4,000 ops and 455 literal bytes per copy.

| Module, node (load) | Today | +4,000 ops | +8,000 ops | +16,000 ops | Per 1,000 ops (cold / swap) | CART2 2.12 row | Headroom at this load |
|---|---|---|---|---|---|---|---|
| wasm EH, node 26 (17.7) | 79.6 / 76.8 | 85.3 / 82.5 | 89.1 / 86.4 | 103.6 / 107.5 | 1.5 / 1.9 | 100 | about 20 ms, 10,000-13,000 ops |
| wasm2js, node 26 (15.2) | 205.2 / 206.1 | 214.8 / 205.6 | 224.1 / 226.7 | 264.9 / 266.3 | 3.7 / 3.8 | 350 | about 145 ms, 38,000 ops |
| wasm EH, node 20 (10.5) | 168.4 / 168.0 | 191.2 / 192.1 | 206.7 / 206.7 | 246.8 / 249.8 | 4.9 / 5.1 | 100, already missed before wave 4; the change is gated at 20 ms per wave (W4 5.1) | about 4,000 ops per wave |
| wasm2js, node 20 (8.9) | 334.9 / 320.8 | 344.5 / 355.2 | 381.5 / 386.1 | 443.1 / 445.6 | 6.8 / 7.8 | 350 | about 15 ms, 2,000 ops |

- **Quiet figures.** W4 5.1 put the wave 4 cart near 285 ms on wasm2js under node 20 when quiet, and MK measured the wave 3 cart at 58 ms on wasm EH under node 26. On those figures, wasm2js under node 20 has about 65 ms of headroom, which is 8,300-9,500 ops.
- **The load matters.** An earlier run of the same cart at loads 47-131 gave:
  - 84.1 / 76.5 on wasm EH under node 26;
  - 262.6 / 278.1 on wasm2js under node 26;
  - 226.2 / 211.1 on wasm EH under node 20;
  - 733.8 / 593.2 on wasm2js under node 20.
- **The binding rows** are wasm2js under node 20 (absolute) and wasm EH under node 20 (the change per wave).

### 1.3 Per tick

**Method.**
- Ticks 31..1300, minimum of 3 rounds.
- `home` is the CART2 home run. `full` is the W4 full 8x8 house (`homefire_w4_full.txt`, 24 items).
- "+4 embers" is the probe engine with four housemates walking, deciding and drawn.

| Module, node (load) | home: today, then +4 embers | full 8x8: today, then +4 embers | Per extra ember, full | With 3 extra, full (interpolated) |
|---|---|---|---|---|
| wasm EH, node 26 (16.3) | 0.321, 0.386 | 0.653, 0.770 | +0.029 | about 0.74 |
| wasm2js, node 26 (11.6) | 1.088, 1.400 | 2.455, 2.833 | +0.095 | about 2.74 |
| wasm EH, node 20 (10.2) | 0.430, 0.549 | 0.857, 1.063 | +0.052 | about 1.01 |
| wasm2js, node 20 (21.1) | 4.137, 5.262 | 9.131, 10.822 | +0.42 | about 10.4 |

**Units in the same window.**
- home: 19,612 average and 58,514 peak today, then 24,341 and 61,581 with 4 embers.
- full: 31,989 and 129,159 today, then 38,935 and 134,469 with 4 embers.

**Native units** (home 3,600 ticks; full 3,000 ticks from tick 30):

| Variant | home average | full average | Notes |
|---|---|---|---|
| Today | 19,215 (peak 58,514) | 34,393 (peak 138,619) | - |
| Engine compiled in, call guarded at the call site, no ember | 19,233 | - | goldens c2aa980c, 421b3331, 717ee4b0 unchanged |
| Engine compiled in, call unguarded, no ember | 20,058 | 35,248 | +843: a call charges the callee's whole body |
| Per ember, drawn only | about +550 | about +690 | - |
| Per ember, deciding and drawn | about +1,000 | about +1,500 | peak +1.7k to +5.3k for 1 to 4 embers |

**Light.**
- `refresh_light` costs about 22,550 units per refresh on the full 8x8 (forced every tick: 56,945 average against 34,393).
- An ember that carried light would cost about 1,100 units per tick while walking.
- **Rule: housemates glow but never light tiles.**

### 1.4 Save space

| Range | Free bits | Rollback (an older build saves the home) | Promise |
|---|---|---|---|
| Core 0..37 | about 537 spare bits in masked fields; none in slots 2 and 3, which are clamped whole | rewritten by every older build | HOMEFIRE's |
| Extension 39, 40, 42 | 6 + 3 + 1 | rewritten | HOMEFIRE's |
| Extension 43..46 | 4 x 31 = 124 | a wave 4 build writes them as 0 | HOMEFIRE's, reserved by wave 4 for this kind of growth |
| 48..62 | 15 x 31 = 465 | never written by any HOMEFIRE build | promised to remixes ("free for you", the guide) |

Slot 41 (the xp) is compared whole by `load_ext`, so it has no spare bits.

### 1.5 Sprite slots and kinds

- The cart uses 58 sprite slots: ids 0..54 and 61..63. Ids 55..60 are free.
- The shipped cart may use at most 60 (CART2 2.12), so 2 slots are left.
- The guide offers slots 55..60 and item kinds 22..31 to creators.
- **This plan uses no slot and no kind by default.** Only the optional CRADLE (D5) needs one slot and kind 22.

---

## 2. What the player does: a play-through

1. **Level 2, any day, 09:00-18:00.** The door menu ends with a new row: **INVITE GLIM**.
   - A knock is heard. GLIM, a grey-blue candle with a blue flame, walks in through the door.
   - GLIM looks around, sits on a free seat and warms up at a lamp.
   - Wick turns to greet them with a short emote beside the head flame.
2. **The player taps GLIM**, and a panel shows GLIM's name and a stage word (NEIGHBOUR).
   - The rows are CHAT, SHARE SNACK (at the crate, table or stove) and SIT BY LAMP (at any lamp, the stove or the hearth). All three work in the user's 5x5 room. Wick walks over and they do it together.
   - Warmth rises, more when the house is cozy or the activity is one GLIM likes.
3. **After three game hours**, GLIM waves at the door and walks home. Tomorrow the row can be used again.
4. **A few days later,** GLIM is a FRIEND. TAPER and STUB can now be invited too: LEFT/RIGHT on the INVITE row picks who. A friend sometimes knocks on their own, late in the afternoon. PLAY A TUNE (music box) joins the rows.
5. **A CLOSE FRIEND** can be asked to PAIR FLAMES. That neighbour becomes Wick's dear one, and there is only ever one.
   - Courting verbs appear: COUNT STARS (stargazer or window), SWAY (music box) and SIT CLOSE (two seats side by side).
6. **At full warmth, with a 7x7 house (level 4) and a free bed,** MOVE IN appears.
   - The next morning the partner arrives through the door with a toast and lives at home from then on.
7. **The partner lives like Wick.** They eat, nap in their own bed, read, tidy and warm up at the lamps.
   - Their head flame shows their mood. Tapping them shows their needs and offers CHAT and CUDDLE.
8. **At night, beside a bed,** the partner's menu offers **FLICKER**.
   - Hearts rise beside the two flames, then the room fades, then a card shows a heart.
   - JOY, COZY and the bond rise.
   - **WISH A SPARK** is the same moment. If the bond is high and a tin lamp is in the house, a little face glows in the lamp the next morning.
9. **The spark becomes a kindling.** It is a small ember that toddles, plays at the sand tub, music box and fishbowl, and drops crumbs.
   - After enough cared-for days it is grown. It stays home, keeps its own bed and helps tidy and tend.
   - There are at most two little embers.
10. **Letters bring family goals.** The dream card shows the household's flames. Wick's cozy and joy are better with company.

---

## 3. Neighbours and the relationship model

### 3.1 The three neighbours

| Name | Wax and flame (look A) | Shape (look B) | Accessory (look C) | Likes (+2 warmth when shared) |
|---|---|---|---|---|
| GLIM | grey-blue wax (STEEL, SLATE), a blue flame (MIST, TIDE, FROST) | twin small flames | a TIDE scarf | lamps (SIT BY LAMP), the fishbowl, stargazing |
| TAPER | beeswax (GLOW, AMBER, EMBER), a usual flame | 2 px taller | a FLAME bow beside the head | the music box, the bookshelf |
| STUB | TIDE wax (TIDE, STEEL, SLATE) | squat (Wick's sit sprite as its stance) | an AMBER satchel | snacks, the stove, the planter |

- **No text uses pronouns or gender.** Any neighbour can be courted (D9).
- **The names are original.** They are plain words for candles and flames.
- **Names checked.** Each F2 name was searched against The Sims, Tamagotchi, Tomodachi Life, Animal Crossing and Stardew Valley by the F2 review (2026-12-12).
  - Dropped, because another game uses the same words in the same role: GO STEADY and SLOW DANCE (Sims interactions), STARGAZE for the courting verb (the Sims 4 telescope), SWEETHEART (a Tomodachi Life status), and GOOD FRIEND (the rung above FRIEND in The Sims, Tamagotchi Connection and Tomodachi Life).
  - Kept, with no hit found: PAIR FLAMES, COUNT STARS, SWAY, DEAR ONE, TAPER, STUB, SIT CLOSE, PLAY A TUNE, SHARE SNACK, SNACK WITH A NEIGHBOUR, COUNT STARS TOGETHER, HAVE A NEIGHBOUR OVER, CHAT WITH A NEIGHBOUR, NEEDS A CLEAR WINDOW, NEEDS TWO SEATS and KNOCKED AT THE DOOR. FAST FRIEND and FIRM FRIEND were both clear. The ladder is NEIGHBOUR, FRIEND, FAST FRIEND (pending the user's pick against FIRM FRIEND, see the renders), CLOSE FRIEND, DEAR ONE. FAST may read as quick, and FIRM reads as plainly closer, so the pick is by eye.
  - Searched on 2026-12-12 for the last two names: CHAT WITH A NEIGHBOUR gave only the plain act of talking to villagers in Animal Crossing and neighbour socials in The Sims 4, with no social of that name, so it stays a plain description. NEEDS A CLEAR WINDOW gave no game text; the only hits were telescope mechanics that need a window or a clear sky (The Sims 2, Oxygen Not Included), a mechanic and not these words.
  - Rule for single words: a plain dictionary verb used on its own (CHAT, EAT, READ) is kept, even where another game has a social of that name. A distinctive phrase, or a verb tied to the same object as in another game (STARGAZE at a telescope), is dropped or offered to the user.
  - Open for the user: GLIM is the currency name in Spiritfarer (a different kind of thing, released in F1), Wick's own stargazer verb STARGAZE matches the Sims 4 telescope verb (released before F2; LOOK UP is one candidate), and the item STARGAZER (also in NEEDS A STARGAZER) is close to the Sims 3 telescope's name. None was renamed.
  - To search and rename before F3 and F4: MOVE IN, TUCK IN, CUDDLE, and PARTNER if it is shown as a stage word.

### 3.2 Meeting: always started by the player

**The INVITE row.**
- The door menu gets one row, appended after WORK, LETTER and SELL.
- `menu_v` holds 4 entries, so this is the only row that fits.
- It shows only when all of these hold:
  - the level is 2 or more;
  - the time is 09:00-18:00;
  - no visit has happened today;
  - Wick is not sulking or at work;
  - the household is not full (section 7).
- In F1 the row reads INVITE GLIM. From F2, LEFT/RIGHT on the row cycles through the neighbours who have been met, plus the next unmet one.

**No neighbour appears unless the player has invited one first.** Before the first invite, no family code runs and no `rnd()` is drawn, so existing tests and goldens are expected to keep their values (section 12). The exception is the door menu itself, below.

**Appending the row still changes two things,** for any test that opens the door menu:
- UP from row 0 now wraps to the INVITE row;
- the panel is one row taller in any frame hashed with the menu open.

Whether any section re-pins is **unmeasured**. The headless test embeds the cart at build time, so the F1 commit runs the full test and lists any re-pin.

### 3.3 Visits

**Arriving.**
- The visitor enters at the door tile, takes a path like Wick's, and picks what to do from the house: sit, warm at a lamp, look at the window or a painting, or wander.
- A visit lasts 3 game hours (4 from FAST FRIEND). The visitor then walks to the door, waves and leaves.
- Leaving after a visit is a visit ending, not a departure: the visitor is never "gone".
- Visitors have no saved needs. Their flame shows how they like the house: BRIGHT when COZY is at least 7,000, DIM below 3,000.

**Tapping the visitor.**
- A on the visitor opens their panel: the name, the stage word, and up to 4 verb rows.
- `live_action` checks embers before its `occ` lookup, because an ember often stands or sits on a furniture tile. Wick on the same tile still wins: a tap there cheers Wick, as today.

**Joint verbs.** A verb is an order: Wick walks to a tile next to the visitor, and both play the use pose for the verb's time.

**Labels.** Every new verb label is 12 characters or fewer, like today's longest (SELL BERRIES), so the panel keeps its width. Examples: INVITE TAPER, SHARE SNACK, SIT BY LAMP, PLAY A TUNE, PAIR FLAMES, MOVE IN, WISH A SPARK, TUCK IN.

### 3.4 Warmth and stages

| Warmth | Stage word in the panel | What it opens |
|---|---|---|
| 0 | (not met) | - |
| 1-24 | NEIGHBOUR | CHAT, SHARE SNACK, SIT BY LAMP; PLAY A TUNE from F2 |
| 25-49 | FRIEND | knocks on their own sometimes (F2); family letters (section 6) |
| 50-74 | FAST FRIEND | 4-hour visits |
| 75-100 | CLOSE FRIEND | PAIR FLAMES (when nobody is Wick's dear one yet) |
| 100, after PAIR FLAMES | DEAR ONE | MOVE IN (section 3.6) |

Warmth 100 stays in the save, but the panel reads CLOSE FRIEND until a neighbour has been chosen with PAIR FLAMES (F2), so warmth alone never makes a dear one. F1 has no PAIR FLAMES, so it never shows DEAR ONE.

**Gains** (tuning constants in the tuning block):
- CHAT +3.
- SHARE SNACK +5: both eat at the crate, table or stove, and each snack costs 2 beads as `V_SNACK` does (CRUMBS, free, below 2 beads).
- SIT BY LAMP +5, and PLAY A TUNE +5 (F2).
- +2 when the verb is one the neighbour likes.
- +2 at the end of a visit to a cozy house.
- Courting verbs +6.
- At most +12 per day per neighbour.

At +12 a day, CLOSE FRIEND takes about 7 visits and warmth 100 about 9.

**No decay by default** (D13). Warmth only rises.

### 3.5 Courting

- **PAIR FLAMES** is a verb at CLOSE FRIEND. That neighbour becomes the dear one (2 bits), and the other neighbours stay friends.
- **The courting verbs** each need the furniture they name:
  - COUNT STARS: the stargazer or a window, at night;
  - SWAY: the music box;
  - SIT CLOSE: two free seats side by side.
- A panel shows at most 5 rows (`menu_v`): a neighbour's four, and PAIR FLAMES from CLOSE FRIEND while nobody is the dear one. For the dear one they are always CHAT, COUNT STARS, SWAY, SIT CLOSE and SHARE SNACK (so SNACK WITH A NEIGHBOUR can be done in any visit). Asking for a verb the house cannot do toasts what it lacks (NEEDS A STARGAZER, A CLEAR WINDOW, A MUSIC BOX or TWO SEATS; the window hint shows while the stargazer is above the house's level). A verb is checked again when it starts: selling the furniture on the way cancels it, and when the seat pair is still there but the visitor's tile has moved, the visitor is sent to the new tile instead.
- **The dear one's visit** is shown with a short heart emote beside both flames when it starts, held for at most 120 ticks (CART2 1.3).

### 3.6 Moving in

**MOVE IN** is offered at warmth 100 when:
- the house is 7x7 or larger (`HOUSE_N`, level 4 and up);
- there is a free bed (any lie-down item nobody else sleeps in);
- the household has room.

**What the player sees.**
- The answer is always yes. There is no refusal and no fail state.
- If a condition is missing, the row is still shown, and choosing it toasts the reason, for example NEEDS A BED, the same style as `lack_text`.
- The next morning at 08:00, the partner walks in through the door with a toast, and stays.

**What changes.**
- The dear one is now the partner (bit 23 of word 43).
- The bond starts at 60.

### 3.7 What never happens

- No break-ups, no jealousy, no rival.
- No ember leaves the home for good, burns out or runs away (CART2 1.3).
- A neglected ember dims, naps and sulks, then recovers.
- A visit ending at the door is the only leaving there is, and the visitor can always be invited again.

---

## 4. The partner at home

### 4.1 Needs, and how the player reads them

**The needs.**
- The partner has FUEL, REST and JOY, kept 0..10,000 like Wick's and saved at /100.
- TIDY and COZY belong to the house, so they stay Wick's.

**Reading them** (CART2 1.3):
- **The head flame** is the only mood sign in the room. It is BRIGHT with a SPARK core, or DIM, tinted down the ramp, as for Wick.
- **The panel on A** shows:
  - the name;
  - the three needs, with the existing need icons and the HUD's bar style;
  - the bond as a word: DEAR from 60, DEVOTED from 85.
- There are no bars, markers or heart rows over anyone's head.

### 4.2 What the partner does on their own

**Deciding.**
- The partner picks what to do the way Wick does: `use_tile` scoring on their own needs, choosing among eating, sleeping in their own bed, sitting, reading, tuning the music box, warming at a lamp, and light tidying (+TIDY).
- A decision runs at most once per 30 ticks. Decisions are staggered so that at most one ember plans a path in any tick.
- The partner never uses WORK, SELL, design mode or the dream.

**Sharing the house.**
- An ember on a seat or bed marks it busy, and Wick's choice skips busy seats.
- That check sits behind the same guard as the engine, so a home without a family does not run it (section 7).

**At night.**
- The partner sleeps in their own bed and wakes with Wick.
- With no free bed, they nap on a rug or the floor, and REST fills at half rate. This is not a failure.

### 4.3 Bond

- The bond starts at 60 when the partner moves in. It is saved in 7 bits, 0..100.
- It rises by:
  - +2 at each day roll when both the partner's and Wick's FUEL, REST and JOY are at least 4,000;
  - +3 per CUDDLE, up to 2 a day;
  - +5 per FLICKER.
- It never falls below 60 (D13).

### 4.4 The moment: FLICKER

**The name.** The moment's name is FLICKER. The alternatives are SNUGGLE and TWINKLE (D2). The word is the game's own and appears only as a verb row and on the card.

**When it is offered.** The partner's menu shows FLICKER and WISH A SPARK when:
- it is night;
- both are home and awake;
- Wick and the partner are on tiles next to the same bed, or next to two beds that touch;
- it is the first time this night.

The player always starts it. The partner never starts it, and nothing starts it on its own.

**How it looks.** It is implied, all-ages and short. Three fades were rendered (section 8.2); M3 is the default (D4).
1. **Hearts, up to 120 ticks.**
   - Both turn to face each other.
   - The heart icon (`S_I_COZY`, outlined in VOID) rises in a small column between the two head flames. It is beside each flame and never centred above one (the CART2 1.3 emote rule).
   - A soft chime plays.
2. **The fade, about 60 ticks.** One of:
   - **M1 blinds:** bands close over the room;
   - **M2 the lamps flicker:** the room dims in pulses, then goes dark, while the sky stays night;
   - **M3 a curtain:** two VOID panels close from the top and the bottom.
3. **The card, about 60 ticks.** A VOID screen shows a heart at 2x. With M2 it also shows the line FLICKER, FLICKER; with M1 the line is three dots; with M3 there is the heart only.
4. **The room returns.** Both are asleep, and the clock is one game hour later.
   - B skips straight to step 4.
   - No other text, sound or art is involved.

**Effects.**
- JOY +2,000 for both.
- COZY +1,000.
- The bond +5.
- WISH A SPARK also sets the spark-wish bit (section 5.1).

---

## 5. Little embers: the family model

### 5.1 A spark arrives

**When.** At the morning roll after a WISH A SPARK, a spark arrives if:
- the bond is at least 80;
- a TIN LAMP is in the house (S1; or the CRADLE if D5 picks S2);
- there are fewer than 2 little embers;
- the youngest little ember is at least 7 cared days old.

**Deterministic.** The rule draws no `rnd()`: a wish that meets the rule always brings a spark.

**The toast.**
- When the rule is met, it reads A LITTLE SPARK GLOWS IN THE LAMP.
- When it is not met, it gives the missing condition (THE SPARK NEEDS A TIN LAMP), and the wish bit clears.

**Naming.** An arrival card shows the spark and a name. LEFT/RIGHT cycles through the 8 names and A confirms (section 5.5).

### 5.2 Stages

| Stage | Cared days | How it looks | Where it lives | Saved needs |
|---|---|---|---|---|
| Spark (newborn) | 0-3 | a small face in the TIN LAMP's glass (S1) | in the lamp; never walks | none; wants a HUM once a day |
| Kindling (child) | 4-15 | a 5x6 body with a small flame (C1, C2 or C3) | walks, plays, naps on rugs and straw | FUEL, REST, JOY |
| Grown | 16+ | Wick's body in its own colours | its own bed, or a floor nap | FUEL, REST, JOY |

### 5.3 Care

**A cared day.** At the day roll, a day counts for a little ember when:
- **a spark** was hummed to that day, either by the player (HUM on the lamp's menu) or by the partner on their own when the bond is at least 60;
- **a kindling** ends the day with FUEL, REST and JOY all at least 4,000.

A day that does not count adds nothing. Nothing is lost, and no little ember is ever taken away.

**Kindling verbs** (at most 4 rows):
- PLAY (+JOY);
- FEED (a snack);
- TUCK IN (at night, sends it to bed);
- HUM (spark only).

**Kindlings on their own.**
- They play at the sand tub, music box and fishbowl.
- They nap on rugs and straw piles.
- They leave crumbs: TIDY falls faster (section 6).
- The partner and grown embers also PLAY and HUM on their own, so a family grows, more slowly, even when the player only watches.

### 5.4 Grown embers

- A grown ember stays home by default (D8).
- It helps: it scrubs (+TIDY), tends and waters plants, and cooks when the stove is free.
- It has its own needs and its own bed, or a floor nap.
- It counts toward COZY like the partner. Its head flame shows its mood, and the panel on A shows its needs.

### 5.5 Names

- The 8 names are WISP, MOTE, TWIG, NIB, DOT, PIP, SPRIG and CURL. They are saved in 3 bits.
- The arrival card proposes name (day mod 8), and LEFT/RIGHT cycles.
- Each little ember's colour comes from its slot: the first takes the partner's wax, the second takes Wick's (D6). That costs no bits.

---

## 6. Ties to needs, home, progression and dreams

Every tie below runs only when a family exists. The guard is `fam_on`: some warmth, a partner, or a little ember. Homes without a family play exactly as today.

| System | Tie | Size |
|---|---|---|
| COZY | `cozy_target` +500 for each household ember at home, up to +1,500 | tiny |
| JOY | Wick's JOY falls 25% slower while another ember is home | tiny |
| TIDY | each kindling makes TIDY fall 15% faster | tiny |
| FUEL | COOK at the stove feeds every ember at home, with a FAMILY MEAL toast | small |
| REST | each ember needs its own bed; without one it naps on the floor at half rate | small |
| Home | moving in needs a 7x7 house and a free bed; a spark needs a TIN LAMP; the toys gain users; the furniture caps are unchanged, so the family competes for floor space | - |
| XP | through `add_xp`: CHAT +2, a shared verb +4, moving in +50, a spark +50, a little ember grown +100 | tiny |
| Letters | on a family day one neighbour goal takes slot 2 of the letter: HAVE A NEIGHBOUR OVER (an invite or a knock counts), CHAT WITH A NEIGHBOUR, SNACK WITH A NEIGHBOUR, and COUNT STARS TOGETHER on a day that began with a dear one (HUM TO THE SPARK and PLAY WITH A KINDLING join in F4) | small |
| Dreams | the dream title card shows the household's head flames; the pay is unchanged | small |
| Work and money | unchanged; a partner who works some mornings is an F3 stretch item, cut first | - |

**The letter is fixed for the whole day.** It is decided by bits saved at the day roll (word 43): bit 26 "this day started with a family", bit 30 "and with a dear one", and bits 27-29, the low 3 bits of the letter day. Goals already shown never change in the middle of a day, and a reload mid-day keeps them. Homes without a family keep the 16-goal letter, so their letters are unchanged.
- **Slots 0 and 1 are the 16-goal letter's.** Only slot 2 changes, so a build that does not know the flag (F1) draws the same first two goals.
- **The stamp tells a fresh flag from a stale one.** A build that does not know bit 26 keeps it and rolls its own letter at 07:00. F2 reads the flag only when the stamp is the letter day's, so after F2, F1, F2 it shows the letter F1 rolled. One day in eight a stamp matches by chance (F1 played exactly a multiple of 8 days).
- **COUNT STARS TOGETHER needs a dear one,** so it is drawn only on a day that began with one, and the letter never asks for a goal the player cannot reach. A dear-one flag with no dear one (forged, or dropped by the below-75 repair) is dropped on load. The letter line also says what is missing when the window is hidden (NEEDS A CLEAR WINDOW, or NEEDS A STARGAZER once the house is level 6). It is worked out once when the letter opens, and while a visitor is in the house it only checks that a window or stargazer is placed, so a hidden window shows no line then (the verb still toasts it).

---

## 7. The housemate engine

**Data.** One small table holds up to 3 embers:
- tile, next tile and path;
- facing, pose, action and timer;
- which character it is: neighbour id, partner, or little ember slot.

The measured probe (969 ops for up to 4 embers) is the starting point.

**Thinking.**
- When idle, an ember scores the house with the shared `use_tile` code on its own needs, then plans with the shared `bfs`.
- Visitors score by their likes, because they have no needs.
- At most one ember plans per tick.
- Embers pass through each other and through Wick, so there is no collision code.

**Drawing.**
- Embers are drawn inside `draw_objects`' depth pass, like Wick: `zmode(3)` at 8*(x+y+1).
- Each ember gets a shadow, its palette remap and its head flame.
- When hidden behind furniture, it gets the 6-probe x-ray plus the `zmode(4)` see-through shape.

**Light.** Embers glow and never light tiles (section 1.3).

**The guard.**
- Every entry point is called behind a check at the call site: `if (hm_live != 0) { hm_tick(); }`. A call charges the callee's whole body.
- Measured: +18 units per tick with no ember present, against +843 unguarded, with the goldens unchanged.

**Random numbers.**
- Family code draws `rnd()` from the cart's shared stream, so a replay stays deterministic.
- It draws nothing while no ember is live.
- The probe's private generator is not used.

**The cap.**
- At most 3 extra embers are on screen: the partner and two little embers, or any visitors that fit.
- When three are home, the INVITE row is hidden and friends do not knock.
- A spark in its lamp has no brain. It counts toward the cap because it has a menu and a face, but it costs only its face draw.

**The tap order.** In `live_action`:
1. Wick (cheer);
2. an ember on the cursor tile (its panel);
3. `occ` (the item's menu);
4. the door;
5. walk.

---

## 8. Art list (160x144, the Ember Pocket palette)

### 8.1 What is drawn, and its cost

| Piece | Size | How it is drawn | Sprite slots |
|---|---|---|---|
| Neighbour bodies (GLIM, TAPER, STUB) | 7x8; TAPER 7x10 in look B; STUB 7x7 in look B | Wick's F0/F1/B0/B1, SIT, SLEEP and USE sprites through `pal()` remaps | 0 |
| Neighbour flames | 5x5; GLIM twin 3x4 in look B | FLAME0/1 remapped (GLIM: AMBER to MIST, BLAZE to TIDE, GLOW and SPARK to FROST); FLAME_S0/1 for twins | 0 |
| Accessories (look C) | 2-5 px | a scarf, bow or satchel from `rect` and `pset` | 0 |
| Partner | as their neighbour look | the same | 0 |
| Spark in the lamp (S1) | 3x3 face in the lamp glass | `rect` plus `pset` over the TIN LAMP | 0 |
| Spark in a cradle (S2) | 13x5 cradle | a new item kind with its own sprite | 1 slot and kind 22 |
| Spark in a cup (S3) | 7x3 cup | primitives on a table tile | 0 |
| Kindling (C1, C2, C3) | 5x6 body; C3 has the 5x5 flame | `rect` plus `pset` body, eyes and cheeks, with FLAME_S0/1 (C3: FLAME0/1) | 0 |
| Grown ember | 7x8 | Wick's sprites through a per-ember remap | 0 |
| Hearts | 5x5 each | `S_I_COZY` with a 1 px VOID outline, beside the two flames, for at most 120 ticks | 0 |
| Fade (M1, M2, M3) | the room | blinds, dim pulses, or two VOID panels | 0 |
| Card | full screen | VOID, `S_I_COZY` at 2x, and an optional line | 0 |
| Panels | the menu panel | text and the existing need icons | 0 |

### 8.2 The rendered options (picked by eye)

**How they were made.**
- Each option was drawn by patching a scratch copy of the cart and running it on the native headless runner.
- The room frames use the user's room (`homefire_v1_day4_cot.txt`: 5x5, level 4) and the 7x7 block fixture (`homefire_w4_7x7_block.txt`).
- Each frame is labelled. The three sheets are returned with this plan for the user to pick from; they are not committed.

**Sheet 1, the neighbours next to Wick.** It shows the three looks on a strip, then in the user's room. Every look costs 0 slots.
- **A colour:** wax and flame colours only. In the room, GLIM's grey sits close to Wick's white.
- **B shape** (recommended): colours plus a silhouette each. TAPER is tall, STUB is squat and GLIM has twin flames. This reads best among the furniture.
- **C accessory:** colours plus a scarf, bow or satchel. The accessories are 2-5 px and hard to see at 1x.

**Sheet 2, the little embers next to Wick.** It shows the strip, then the 7x7 house with Wick, TAPER as the partner, a kindling and a spark.
- **S1, the lamp** (recommended): 0 slots and 0 kinds. It needs a TIN LAMP.
- **S2, the cradle:** 1 slot and kind 22, both from the ranges promised to creators.
- **S3, the cup:** 0 slots, but it needs a placement rule.
- **C1, Wick's colours.**
- **C2, the other parent's colours.**
- **C3, a big flame on a small body.**
- Recommended (D6): C2 for the first little ember, C1 for the second.

**Sheet 3, the moment.** It is set in the user's room at night, in three frames each: hearts, the fade, and the card.
- **M1, hearts then blinds then dots.**
- **M2, hearts then the lamps flicker then FLICKER, FLICKER.**
- **M3, hearts then a curtain then a heart** (recommended): the calmest and the cheapest.

**The prototype code** for all the options together measured +1,087 ops. One pick of each is expected to cost about 350-450.

---

## 9. Saves and migration

### 9.1 Where: slots 43..46

- Wave 4 reserved the extension words 43..46: written as 0 and included in the checksum in slot 47.
- The family uses them (D1). Nothing else in the layout moves.
- `HF_VERSION` stays 1, and `HX_MAGIC` stays.
- Slots 48..62 stay untouched, as the guide promises.

### 9.2 The layout

Each word holds 31 bits, the same as every other word of the block. In total, 121 of 124 bits are used (only word 44 bits 28-30 are spare).

**Word 43, the lane** (F1 uses bits 0-6 and 25; F2 bits 0-22 and 25-30):

| Bits | Field | Range |
|---|---|---|
| 0-6 | GLIM's warmth | 0..100 |
| 7-13 | TAPER's warmth | 0..100 |
| 14-20 | STUB's warmth | 0..100 |
| 21-22 | dear one | 0 none, 1..3 |
| 23 | the partner lives here | 0/1 |
| 24 | a spark is wished for | 0/1 |
| 25 | a visit happened today | 0/1 |
| 26 | this day started with a family (letter) | 0/1 |
| 27-29 | the letter day's low 3 bits (the stamp of bit 26) | 0..7 |
| 30 | that day also began with a dear one | 0/1 |

**Word 44, the partner** (F3):

| Bits | Field | Range |
|---|---|---|
| 0-6 | FUEL / 100 | 0..100 |
| 7-13 | REST / 100 | 0..100 |
| 14-20 | JOY / 100 | 0..100 |
| 21-27 | bond | 0..100 |
| 28-30 | spare | - |

**Words 45 and 46, one little ember each** (F4):

| Bits | Field | Range |
|---|---|---|
| 0-1 | stage | 0 none, 1 spark, 2 kindling, 3 grown |
| 2-6 | cared days | 0..31 |
| 7-9 | name | 0..7 |
| 10-16 | FUEL / 100 | 0..100 |
| 17-23 | REST / 100 | 0..100 |
| 24-30 | JOY / 100 | 0..100 |

**Not saved.**
- Positions. On load, the partner and the grown embers stand by their beds, kindlings stand on a rug or by the door, and a spark is in its lamp.
- A visit in progress. A reload ends the visit, but the "visited today" bit stays set.

### 9.3 Writing and reading

**`ext_used()` gains the family.** It also returns true when any of the four family words would be non-zero.
- Without this, `pack_ext` writes all ten words as zero.
- A home with warmth but no rank, merit or dream best would then save no family at all.
- The `v1` fixtures have no extension block at all.

**`pack_ext`** packs the family words into x[5..8], and slot 47's checksum covers them.

**`load_ext`.**
- It decodes them after the existing fields, under the same acceptance rule: `HX_MAGIC`, the checksum, the day, and the xp.
- Every field is clamped.
- An inconsistent block is repaired toward "less", for example:
  - a partner bit with no dear one drops the partner;
  - a little ember with stage 0 is cleared.
- A block that is not readable leaves the family empty and never rejects the save, as today.
- The visited bit counts only on the block's own day: a block from an earlier day than the core's gives warmth and no visit.

**A new game.** A new home has no family, so `ext_used()` stays false and the new-game words stay the CART2 2.9 words.

**Words this build does not own.** `load_ext` keeps words 43..46 as loaded, without the bits this build owns (F1: bits 0-6 and 25 of word 43; F2: bits 0-22 and 25-30), in `ext_raw`. `pack_ext` writes them back and replaces only the build's own bits, so a build that knows less never wipes a later wave's family data. `ext_used()` counts them, so a block that holds only later words is still written. A forged value in a bit F1 reads is clamped as before. Words 44..46 are reserved for F3 and F4.

**`zero_save`** clears 0..47 and 63 already, so NEW HOME clears the family with the rest of the home.

### 9.4 Existing saves

- All 16 HOMEFIRE save fixtures have slots 43..46 = 0 (measured, `console/tests/fixtures/homefire_*.txt`).
  - 7 of them carry an extension block (`HX_MAGIC` in slot 38).
  - 9 have none.
- The user's real saves were written by wave 4 or older builds, which write 43..46 as 0 or not at all.
- **So every existing save decodes to "no family",** and it loads and re-saves its slots 0..47 exactly as the wave 4 cart does. There is nothing to migrate.

### 9.5 Hot swap

**The problem.**
- `reloaded()` re-reads the block only when `!ext_used()`.
- After a swap into family code from code without the family, any home with a rank or a dream best already has `ext_used()` true. The new family globals would come up empty, and the next autosave would write 43..46 = 0.

**The fix.**
- `reloaded()` gains a family-only read.
- It runs when the family globals are empty and slot 0 is a version 1 save.
- It applies `load_ext`'s acceptance rule and decodes only words 43..46. It does not reset rank, merit or the dream fields, which `load_ext` would.
- A swap between two family builds keeps the globals as they are.
- F2 names its visit flag `vis_on`, not F1's `fm_on`, so a swap from F2 back to F1 during a visit starts F1's own flag at 0 and F1 never indexes cell 0. A swap from F1 into F2 during a visit starts `vis_on` at 0, which ends the visit.

### 9.6 Rollback

**What an F1 build does with an F2 save.** It keeps every bit and word it does not read (9.3), through autosaves, DESIGN saves and SAVE NOW. It loses nothing, and what it gets wrong is the letter:
- On a family day (bit 26 set) F1 draws the day's letter from its 16 goals, as it always does. Slots 0 and 1 are the goals F2 shows. Slot 2 is a neighbour goal in F2 and another goal in F1, and its done bit stays with the slot, so a goal F2 paid in slot 2 can show as open in F1, and the other way round. F2 alone pays what F2 asks for.
- F1 rolls its own letter at 07:00 and leaves bit 26 and the stamp as they were. F2 then ignores the stale flag (9.3, section 6), so F2, F1, F2 reads the letter F1 rolled.

**What an older build does with a family save.** (Builds older than F1 do not keep the family.)
- A wave 4 build (an old tab, or a draft based on it) loads a family save normally. The block passes its checksum, because the checksum covers 43..46 as stored.
- It ignores the family. Its next autosave writes 43..46 = 0, which **erases the family**. All its own fields survive.
- This is the same kind of loss as W4 R1, and it is pinned by a test (section 12).
- A home whose block holds only the family (no rank, merit or dream best) loses the whole block: wave 4 writes 38..47 = 0. Its day and xp are in the core, so only the family is lost.

**Avoiding it.** Only slots no HOMEFIRE build writes (48..62) would avoid the loss, and those are promised to remixes (D1).

### 9.7 Alternatives considered

| Option | For | Against |
|---|---|---|
| **43..46 only** (recommended) | inside HOMEFIRE's own block; no promise broken; 121 bits fit | a wave 4 build erases the family on its next save |
| Mirror into 48..62 as well | survives a wave 4 build | breaks the guide's promise of 48..62 to remixes; a remix that uses them would clash with the shipped cart |
| Spare core bits (about 537) | no extension needed | every older build rewrites them; the fields would be spread over many words |
| `HF_VERSION` 2 | older builds refuse the save, so they never write it | older builds offer NEW HOME, which can wipe everything: the same trade W4 2.7 rejected |

---

## 10. Cost, and how to make room

### 10.1 Ops per wave (estimates; each wave measures its own)

| Wave | Content | Ops | Literal bytes | Ops after the wave |
|---|---|---|---|---|
| F1 | the engine for one ember; the INVITE row; the visit; CHAT, SHARE SNACK, SIT BY LAMP; warmth; the panel; word 43; one look | 1,500-1,800 (cap 2,000) | about 250 | about 36,700 |
| F2 | all three neighbours; stage effects; knocks; PLAY A TUNE; PAIR FLAMES and the courting verbs; the family letter pool | about 1,500 | about 250 | about 38,400 |
| F3 | the partner at home (needs, choices, own bed, busy seats); bond; FLICKER with its fade and card; word 44 | about 3,000 | about 200 | about 41,400 |
| F4 | sparks, kindlings and grown embers; care verbs; names; the COZY, TIDY and meal ties; the dream card; words 45 and 46 | about 2,500 | about 250 | about 43,900 |

**Totals.**
- About 8,800-9,000 ops and about 950 literal bytes.
- About 1,100 ops would be left on the 45,000 row.
- **Any HOMEFIRE work after F4 needs one of the options in 10.4.**

### 10.2 Compile time per wave (from the slopes of 1.2)

| Wave | Ops | wasm EH, node 26 | wasm2js, node 26 | wasm EH, node 20 (change gated at 20) | wasm2js, node 20 |
|---|---|---|---|---|---|
| F1 | 2,000 | +3 to +4 | +7 to +8 | +10 | +14 to +16 |
| F2 | 1,500 | +2 to +3 | +6 | +7 to +8 | +10 to +12 |
| F3 | 3,000 | +5 to +6 | +11 | +15 | +20 to +23 |
| F4 | 2,500 | +4 to +5 | +9 to +10 | +12 to +13 | +17 to +20 |
| All | 9,000 | +14 to +17 | +33 to +34 | +44 to +46 | +61 to +70 |

**Where the whole design lands** (cold load):

| Module, node | At this plan's load | On the quieter figures (W4, MK) | Row |
|---|---|---|---|
| wasm EH, node 26 | about 93-97 ms (load 17.7) | about 81-84 ms (W4 5.1: 66.8) | 130 (was 100) |
| wasm2js, node 26 | about 238 ms (load 15.2) | about 213 ms (W4 5.1: 180.4) | 450 (was 350) |
| wasm2js, node 20 | about 396-405 ms (load 8.9) | about 346-355 ms (W4 5.1: about 285) | 450 (was 350) |

**What that means for each wave.**
- **F1** is estimated at 349-351 ms at this measurement's load, which is on the 350 row, and near 300 ms on W4's quiet figure. A 1,500-op F1 would be about 345 ms at this load.
- Each wave's estimate on wasm EH under node 20 is under the 20 ms change gate. F3 is the largest, at about 15 ms.
- **F2 onwards** needed D11 decided, or room made with 10.4. D11 is decided (2026-12-12): the larger-cart rows of CART2 2.12 apply.

### 10.3 Per tick

**While an ember is home** (a visit in F1 and F2; the partner always, from F3):
- about +1,000 units in the home run, and +1,500 to +1,750 in the full 8x8;
- about +0.05 ms on wasm EH under node 20.

**At the cap of 3 extra embers in the full 8x8:**
- about 1.01 ms on wasm EH under node 20 at load 10.2, against the 1.0 row;
- 0.74 ms on node 26;
- 2.74 ms on wasm2js under node 26.
- Wasm2js under node 20 is already over the 4.0 row for a full house today (W4 D8).

**Peak units** stay near 135-140k, against a 250k target.

**Mitigations, in order:**
1. Staggered thinking: one ember plans per tick, and a decision runs at most once per 30 ticks.
2. Sparks have no brain. Sleeping embers are drawn but do not think.
3. The x-ray of an idle ember is recomputed every second tick.
4. On an 8x8 house only, the cap becomes 2 extra embers on screen. The third ember is shown "out in the yard" at the door when needed. This is a design change, taken only if 1-3 are not enough.

### 10.4 How to make room

| Option | Room it makes | What it takes | Recommendation |
|---|---|---|---|
| a. Gate wasm2js on node 26; record node 20 as information, as wasm EH under node 20 is today | the whole design lands near 238 ms against 350 | a gate change only; the user decides (D11) | recommended, not taken |
| g. Larger rows for larger carts: over 30,000 ops, 450 ms on wasm2js and 130 ms on wasm EH, still gated on node 20 | the whole design lands near 396-405 ms under load against 450 | a gate change only | **taken: the user's choice for D11 (2026-12-12)** |
| b. A compiler or runtime speed-up | each 10% on wasm2js under node 20 is about 28-33 ms, or 4,000-5,000 ops | core work under RC, with its own plan and gates | later; it helps every cart |
| c. A diet of the cart | unmeasured. The text tables total 1,720 ops, about 12.8 ops per toast case; merging toasts and sharing helpers might recover about 1,000 ops | cart work, with re-pins wherever text or frames change | only if a and b are refused |
| d. A lazy-loaded family part | none for players with a family, who compile all of it anyway | a cart is one source and imports are refused; it needs page and core work | not recommended |
| e. Pack text into one literal | about 1,000 ops of switch cases | the language has no substring slicing (`T[a..b]` is a parse error; only `arr[..]` exists), so it needs a new native | not now |
| f. Raise the 45,000 ops row to about 50,000 | room on the ops row only | the time rows still bind, so alone it buys nothing | only together with a or b |

---

## 11. Waves

Each wave is a set of small commits, in this order:
1. the cart change;
2. its tests;
3. the measured numbers in this plan and in CART2 11.4.

Each wave's look is rendered and picked before it is committed.

### 11.1 F1, one visiting neighbour (build next)

**In.**
- **The engine,** for one ember: path, choices from the house, depth draw, head flame and x-ray. It is called behind the `hm_live` guard.
- **The INVITE GLIM row,** appended to the door menu:
  - level 2 or more;
  - 09:00-18:00;
  - once a day;
  - not while Wick is sulking or at work.
- **The visit:** a knock, GLIM entering, wandering, sitting and warming, and leaving after 3 game hours with a wave at the door.
- **A on GLIM** opens the panel: the name, the stage word, and the rows:
  - CHAT, anywhere;
  - SHARE SNACK, at the crate, table or stove;
  - SIT BY LAMP, at any lamp, the stove or the hearth.
  - All three work in the user's 5x5 room: its save has a crate (whose menu already offers SNACK), a tin lamp and 81 beads.
- **Warmth** with the gains and the daily cap of 3.4, plus the likes bonus. The stage words exist, but nothing beyond them is unlocked yet.
- **XP:** CHAT +2, a shared verb +4.
- **Saves:** word 43 bits 0-6 and bit 25; `ext_used`, `pack_ext` and `load_ext`; the family-only read in `reloaded()`.
- **The look of GLIM** picked by D3.
- 6-8 new toasts and verb names.

**Out.**
- TAPER and STUB.
- Knocks, PLAY A TUNE, courting.
- The partner, the moment, little embers.
- Family letters and the dream card.
- Any new sprite or kind.
- Words 44..46.

**Size.** A target of 1,500-1,800 ops, capped at 2,000 (10.2). If it runs over, cut in this order:
1. SIT BY LAMP;
2. SHARE SNACK;
3. the visitor's x-ray, so they are simply hidden behind tall furniture.

**Cost per tick.** With no visit, the guard costs a mean of +27.9 units a tick on the home run (median +28, largest single tick +267 at tick 90, entry 30,191 to 30,014), measured at the end of F1. The +18 of the first plan was the estimate; the build after the review fixes (7862fdf) measured a mean of +39.8, median +40, entry +18, largest tick +279 at tick 90. During a visit, +1,000 to +1,750 units.

**Done when:**
- The F1 tests of section 12 pass.
- The goldens of 12.1 are unchanged, or each re-pin is listed with its cause, which can only be the door row.
- The measured ops, literal bytes and load change are recorded.
- The user has picked GLIM's look by eye.

**F1 as built (2026-12-11).** Look B for GLIM.
- Size: 36,641 code ops and 19,878 literal bytes at the end of F1, against 34,911 and 19,716 for the frozen wave 4 cart: +1,730 ops and +162 bytes, inside the 1,500-1,800 target of 11.1 (the cap is 2,000), with every feature kept. The review fixes had left 36,715 (+1,804); the GLIM goal fix added 21 ops and the words kept for later waves 89, then 184 ops of savings brought it back. 0 records on both committed modules. The family globals are 15 (`fm_warm` and `fm_vis` saved, `ext_raw` the words kept for later waves). The F1-only functions cost: `draw_glim` 283, `fam_order` 178 (157 with the kind mask), `fam_tick` 174, `fam_join` 126, `fam_step` 72, `glim_toast_text` 58, `fam_stage` 56, `fam_warm_up` 48, `on_glim` 33, `fam_invite` 32, `fam_menu` 25, `fam_leave` 23 (measured before the last review fixes).
- Savings found to stay inside the budget: the dream globals were renamed with no cost, the GLIM draw reuses Wick's sprites through `pal()`, and one `use_tile` search serves SHARE SNACK and SIT BY LAMP. At the end: or-chains of equal tests became bit masks (the sleeping verbs 48 and the bed kinds 30, two sites each; the kinds SHARE SNACK uses, 21), the five need words load in one loop (25), a panel range test replaced five compares (36) and a state range test three (24). A `const` whose value names another `const` compiled to 0 with no message (a compiler bug, since fixed), so the masks are literal numbers. Moving the family toasts into `toast_text` would have saved 10 ops and cost +32 units a tick on average, so they stay in `glim_toast_text`. Turning `bfs` into a loop over four offsets saves 112 ops and costs +9 units a tick and +2,400 at the peak; it was not done.
- Compile time (measured on the 36,394-op cart before the review fixes; re-timed at landing) against the frozen wave 4 cart, 7 rounds interleaved, minimum cold load, at load 4.9 to 6.0 (no verdicts): wasm EH node 26 63.3 to 66.4 ms; wasm2js node 26 171.5 to 172.3 ms; wasm EH node 20 154.5 to 161.5 ms; wasm2js node 20 271.6 to 284.9 ms (gate 350).
- Deviations: GLIM has no x-ray, so GLIM is hidden behind tall furniture (cut 3 of 11.1); GLIM is not drawn while Wick works; the stage word reads NEIGHBOUR at warmth 0; and A on GLIM wins over A on Wick when they share a tile.
- Measured cost on the home run (committed EH module, seed 0xC0FFEE, exact units, per tick over the 3,600 ticks, frozen wave 4 cart to the final cart): entry 30,191 to 30,014 (the build had been +18 at 7862fdf; the need loop is cheaper), peak 58,514 to 58,514, average 19,216 to 19,244 (mean +27.9, median +28, largest single tick +267 at tick 90 with the menu open). At 7862fdf it was mean +39.8, median +40, entry +18, largest tick +279 at tick 90. The goldens did not move. The first version of this note said "about +25 per tick"; that was wrong, and the +18 of 11.1 was the estimate. The cart before the last fixes measured mean +64 and median +72 per tick, of which the `hint_name` guard (it runs twice a frame, shadow and text) cost about +32, the `tick_live` guard about +16, the `draw_glim` guard about +9 and the `minute_step` guard about +1.5. The GLIM hint now sits in `glim_hint()` behind one `fm_on` test, and the panel-open pause moved to the top of `fam_tick`. The family's toasts sit in their own switch (`glim_toast_text`) because four more cases in `toast_text` cost about +170 units on every frame with a toast up. Compile time was not re-measured after the last fixes; it is measured at landing.
- Review fixes: WORK is refused during a visit; A on the door cell opens the door menu even with GLIM on it; the hint reads GLIM A:VISIT; GLIM's panel is clamped to the screen and GLIM stops walking while it is open; during a shared verb GLIM stands on the free side of Wick's tile (6 px right when the cell to the right is walkable, else 6 px left; the user can pick by eye from the renders); the visited bit is read only on the block's own day; a verb at warmth 100 shows no NO MORE WARMTH TODAY, and XP is paid for every verb until the visit's allowance (FM_VISIT_WARMTH_CAP) is spent, which differs from 11.1 only above warmth 95.
- Second review fixes: GLIM's three verbs obey the critical override (a refused row, a second A forces; SHARE SNACK is free while FUEL is the critical need); GLIM walks off the door tile at once after a verb, so A on the door is never hidden behind GLIM; furniture set down on GLIM's tile moves GLIM to the nearest reachable tile and drops a verb whose tile was covered; the stage word stops at CLOSE FRIEND (3.4); GLIM's parting bonus is not tried once the allowance is spent, so no NO MORE WARMTH TODAY toast shows as GLIM leaves.
- Third round: a covered goal tile retargets GLIM (s41 item 13; the check fails without the fix), and F1 keeps words 43..46 it does not own (9.3; s42 pins later bits in 43 and words 44..46 through a DESIGN save and SAVE NOW). Native headless: 2,398 checks, 0 failed; life run peak 163,066 units.
- Tests: s41 and s42 pass; s42 also pins the rollback of a block that holds only the family. The wave 3 swap check now counts 55 added globals (15 for the family). The goldens c2aa980c, 421b3331 and 717ee4b0 did not change, and no existing section re-pinned.

### 11.2 F2, three neighbours and courting

**Content.**
- TAPER and STUB.
- LEFT/RIGHT on the INVITE row.
- Friends knock on their own: on about half the days (a hash bit of the day), once, in the hour from 16:00 (so the INVITE row is free until then and the visit runs past 19:00), the dear one first, from FRIEND, and only after the first invite.
- PLAY A TUNE.
- 4-hour visits from FAST FRIEND.
- PAIR FLAMES, COUNT STARS, SWAY and SIT CLOSE.
- The family letter: a neighbour goal in slot 2, with bits 26-30 of word 43.

**Size.** About 1,500 ops was the target; the user said on 2026-12-12 to just raise the limit for larger games, so the larger-cart rows apply and the count is not capped here.

**Needs:** D9 and D13 (defaults), and D11 (decided 2026-12-12: the larger-cart rows, 10.4 g).

**F2 as built (2026-12-12).** +1,932 ops and +227 literal bytes over F1 (36,641 to 38,573 ops; 19,878 to 20,105 bytes), 0 records on both committed modules; the larger-cart rows apply (D11, 10.4 g).
- Review round 1 fixes: the heart lasts 120 ticks, a shared verb pays 4, letter goals count past the warmth cap, a swap from F1 mid-visit ends the visit, a courting verb is checked again at the join, PLAY A TUNE, SWAY and SHARE SNACK tick their goals, the dear one's panel always lists the courting rows, knocks come late and now and then, and the letter keeps slot 2 for a neighbour goal with a stamp in word 43 (9.2). Stage word GOOD FRIEND became FAST FRIEND (3.1). The door menu is 72 px wide when INVITE is the last row, to fit the cycle marker.
- Review round 2 fixes: the visit flag is `vis_on` (9.5); a dear-one flag needs a dear one on load (6); SIT CLOSE sends the visitor to the new tile when the seat pair is still there; the COUNT STARS TOGETHER letter line and its toast say what is missing (NEEDS A CLEAR WINDOW below level 6); a knock counts for the neighbour goal (now HAVE A NEIGHBOUR OVER); the dear one's panel has SHARE SNACK as a fifth row; nobody knocks while Wick is out cold; a moved (not sold) music box toasts NOTHING TO DO HERE; Wick's emote bubble moves to the left of Wick while the visitor stands on the right. Plan prose, comments and check names say dear one, not sweetheart.
- Units (native headless runner, seed 0xC0FFEE, exact units, measured the way 11.1 did: per tick, `ec_stat(1)`; entry is `ec_stat(13)`). Entry 30,014 (F1) to 30,059 (F2), wave 4 30,191. Home run, no family, 3,600 ticks: mean 19,243.7 (F1) to 19,112.9 (F2), peak 58,514 to 58,663; the largest single tick over F1 is +311 at tick 883 and over wave 4 is +416 at tick 91 (F1 was +267 at tick 90, the guard of 12.1). Visits are 700 ticks from the invite, against the same save with the door menu opened and closed; the largest delta is the one tick that the visit adds the most to.

  | Case | Mean units | Mean over no visit | Largest tick | Largest single-tick delta |
  |---|---|---|---|---|
  | TAPER visit, 5x5 room | 21,773 | +1,407 | 64,648 | +43,116 |
  | STUB visit, 5x5 room | 21,768 | +1,402 | 64,648 | +43,116 |
  | TAPER visit, full 8x8 house | 32,630 | +1,596 | 128,598 | +98,245 |
  | STUB visit, full 8x8 house | 32,637 | +1,603 | 128,598 | +98,245 |
  | SWAY (a courting verb), full house | 32,388 | +1,442 | 128,179 | +96,846 |

  The letter screen with COUNT STARS TOGETHER not yet done cost 37,937 units a frame in the 5x5 room and 68,266 in the full house when the lack was found every frame; it is found once when the letter opens, and the screen now costs 21,511 and 30,171. The native run's goldens did not move. Not done: STUB's walk cycle and a two-heart emote (nits). The look and stage-word renders go to the user to pick by eye; the pick is recorded in 3.1.

### 11.3 F3, the partner moves in, and the moment

**Content.**
- MOVE IN, and the partner arriving.
- The partner's needs, choices, own bed and the busy-seat check.
- Bond, CUDDLE.
- FLICKER, with the hearts, the fade and the card.
- WISH A SPARK sets bit 24, which does nothing until F4.
- Word 44.

**Size.** About 3,000 ops.

**Needs:** D2, D4 and D12.

**Stretch, cut first:** the partner working some mornings.

### 11.4 F4, little embers

**Content.**
- The spark rule.
- The arrival card and names.
- Spark, kindling and grown.
- HUM, PLAY, FEED and TUCK IN.
- Care by the partner and grown embers.
- The COZY, JOY, TIDY, meal and bed ties.
- XP.
- The dream card.
- Words 45 and 46.

**Size.** About 2,500 ops.

**Needs:** D5, D6, D7 and D8.

---

## 12. Tests and gates

### 12.1 What must not change (every wave)

- `sec_home`: the goldens c2aa980c, 421b3331 and 717ee4b0, and the home run's units within the guard of 11.1 (mean +27.9, median +28, largest single tick +267 at tick 90 in F1; the +18 first planned was the estimate).
- Every HOMEFIRE save fixture loads and re-saves slots 0..47 exactly as the wave 4 cart does.
- The new-game words at tick 31 are unchanged.
- `sec_wave4_furniture` (s38), `sec_dream_rotation` (s39), `sec_wave4_life` (s40) and the wave 3 sections are unchanged. The only allowed re-pins are frames with the door menu open, and those are listed in the commit.
- No `rnd()` is drawn while the family is empty. The home goldens above check this, because any extra draw would move Wick's choices.

### 12.2 New headless sections

**s41, the visit (F1).** It starts from `homefire_v1_day4_cot.txt`, the user's room at level 4.
1. Move the cursor to the door and open the menu.
2. Pick INVITE GLIM (DOWN to the last row).
3. Wait for GLIM to enter. Pin a frame: GLIM walking, depth-sorted against the cot and armchair.
4. Tap GLIM. Pin the panel frame.
5. CHAT, then SHARE SNACK at the crate, then SIT BY LAMP at the tin lamp.
6. Check the warmth after each verb and the daily cap.
7. Check that the visit ends at the door after 3 hours.
8. Check that the INVITE row is hidden for the rest of the day and shown the next day.
9. Save, FORCE_COLD reload, and check the warmth and slot 47.
10. A starving Wick: CHAT on GLIM is refused and a second A forces it.
11. After a verb on the door tile GLIM leaves it at once.
12. Furniture set down on GLIM's tile moves GLIM to the nearest reachable tile.
13. Furniture set down on the tile GLIM is walking to leaves GLIM short of it, and A there opens the item's menu.

**s42, the save rules (F1).**
- A home with warmth but no rank, merit or dream best writes its block (`ext_used`).
- Forged blocks are ignored and the save is still accepted: a later day, more xp, or a bad checksum.
- Warmth 127 clamps to 100.
- Hot swap: load a family save with rank set into the frozen wave 4 cart, then swap into family code before that cart's first autosave. Otherwise 43..46 are already zero and the test pins nothing. Check that the family is read (9.5).
- Rollback: the frozen wave 4 cart loads a family save, keeps all its own fields, and writes 43..46 = 0. This is pinned so the loss is known (R1).
- Rollback of a family-only block (no rank, merit or best): the frozen wave 4 cart writes the whole block 38..47 = 0 and writes slots 0..37 and 48..63 exactly as it does for the same home with no family; the family cart then loads it with no family.
- Later words: a block with unknown bits in word 43 and non-zero words 44..46 re-saves unchanged except the bits the build owns (F1: 0-6 and 25 of word 43), through a DESIGN save and through SAVE NOW; forged warmth re-saves clamped; a block of later words alone is written back; slot 47 stays valid.
- The two swap tests need a frozen copy of today's cart as the fixture `homefire_wave4.ember`, about 195 KB and test only, like `homefire_wave2.ember` and `homefire_wave3.ember`.

**s45, the neighbours (F2).** The panel rows by stage and by furniture; the INVITE row's cycle; the visit lengths; the knocks (the day's hash bit, the minute from 16:00, the dear one first, the cases that must not knock); PLAY A TUNE, SWAY, SIT CLOSE and COUNT STARS with their warmth, xp and likes; PAIR FLAMES; the heart (set, held 120 ticks, gone even with the panel open); a seat sold while Wick walks to it; the letter goals (INVITE, CHAT, SNACK, COUNT STARS, PLAY A TUNE and EAT A SNACK from the shared verbs, and after the warmth allowance is spent); a play from 08:00 through the knock to COUNT STARS TOGETHER; the day roll (flags, stamp, reload); the letter frame equal to F1's without the flag and different with it.

**s46, the save rules (F2).** All 16 fixtures re-save as in F1 with no family words; the layout of word 43 (three warmths, the dear one, visited, family day with its stamp, the dear-one-day flag) with its repairs; later-wave bits and words 44..46 through a DESIGN save and SAVE NOW, in F2 and in the frozen F1 cart (`homefire_f1.ember`); an F2 save in F1 and back; a hot swap from F1 during a visit; F2, F1 across 07:00, F2 (the stamp); F1's 16-goal letter on a family day; the wave 4 rollback. They are numbered 45 and 46 because s43 and s44 are the F3 and F4 sections below.

**s43, the household (F3, F4).**
- The fixtures `homefire_fam_partner.txt` and `homefire_fam_kids.txt` are made by driving the cart, never by writing words by hand.
- Ten game days, with pinned save words at each day roll.
- A kindling grows to grown on schedule.
- A FLICKER plays its frames.
- A WISH meets and misses the spark rule.
- The household cap hides INVITE.

**s44, the family life run (F4).** Four game days in the style of s40, on the full 8x8 with 3 extra embers. Units: entry at most 2M, peak at most 250k.

### 12.3 Node ABI and size

- `console_abi_test.cjs` (CART2 5.3) loads the cart from node on both committed modules.
- `sec_compiled_size` prints the ops and literal bytes rows, and each wave records its change.

### 12.4 Time (each wave's commit)

- The W4 5.1 method: interleaved rounds, with the load printed.
- The change on wasm EH under node 20 is at most 20 ms per wave.
- The absolute rows follow D11.
- A miss is re-run once on a quiet machine.
- Ticks: the full 8x8 with the wave's embers, on all four configurations (10.3).

### 12.5 By eye

- Each wave's new art is rendered on the user's room and on a 7x7 house: 2-3 options, labelled, with their slot cost.
- The user picks before the art is committed.

---

## 13. Decisions for the user (each with a recommended default)

| # | Decision | Options | Recommended default |
|---|---|---|---|
| D1 | Where the family is saved | **43..46** (HOMEFIRE's own block; a wave 4 build erases the family on its next save). **Mirror into 48..62 as well** (survives a wave 4 build, but breaks the guide's promise of 48..62 to remixes) | **43..46** |
| D2 | The moment's name | FLICKER, SNUGGLE, TWINKLE (not WARM UP: that is already the hearth's verb, `V_WARM`) | **FLICKER** |
| D3 | The neighbours' look (sheet 1) | A colour, B shape, C accessory (all 0 slots) | **B shape**, final pick by eye |
| D4 | The fade (sheet 3) | M1 blinds and dots; M2 the lamps flicker, then FLICKER, FLICKER; M3 a curtain and a heart | **M3** |
| D5 | Where a spark lives (sheet 2) | S1 the tin lamp (0 slots, 0 kinds); S2 a cradle (1 slot and kind 22, from the creators' ranges); S3 a cup on a table (0 slots, needs a placement rule) | **S1** |
| D6 | A kindling's colours (sheet 2) | C1 Wick's; C2 the other parent's; C3 a big flame; or alternate | **C2 for the first, C1 for the second** |
| D7 | How many little embers | 1; 2 (words 45 and 46); 3 (needs smaller fields or 48..62) | **2** |
| D8 | What grown embers do | stay home and help; move next door and visit (reads as a departure, CART2 1.3); stay little forever | **stay home and help** |
| D9 | Who can be courted | any of the three, with no gender or pronouns in text; one fixed dear one | **any of the three** |
| D10 | When a spark comes | only after WISH A SPARK; after any FLICKER once the rule holds | **only after a wish** |
| D11 | The compile-time gate that binds (wasm2js under node 20) | a. gate wasm2js on node 26 and record node 20, as for wasm EH under node 20 today; b. keep the 350 ms row and stop the family at about F2, or fund a compiler speed-up first; c. keep the row and diet the cart | **Decided by the user on 2026-12-12: "Just increase the limit for larger games"** (10.4 g: a cart over 30,000 ops gets 450 ms on wasm2js and 130 ms on wasm EH, gated on node 20 as before) |
| D12 | What moving in needs | a 7x7 house (level 4) and a free bed; any house with a free bed | **7x7 and a free bed** |
| D13 | Warmth and bond decay | none; slow decay after 7 days without a visit, never below the stage floor | **none** |

---

## 14. Risks and contingencies

| # | Risk | Mitigation or contingency |
|---|---|---|
| R1 | A wave 4 build (an old tab or a draft based on it) saves a family home and erases the family | Pinned in s42. D1's mirror is the only fix, and it breaks the remix promise. The W4 note on drafts applies: a tab with a saved HOMEFIRE draft runs that draft |
| R2 | Compile time: the whole design lands near 346-355 ms quiet on wasm2js under node 20, against 350 | D11 decided (10.4 g: 450 ms for a cart over 30,000 ops); F1 targeted 1,500-1,800 ops; 10.4 b and c stay open |
| R3 | Per tick: a full 8x8 with 3 extra embers is about 1.0 ms on wasm EH under node 20 at load 10 | The mitigations of 10.3, in order, with each wave measured quietly |
| R4 | About 1,100 ops left after F4 | 10.4; the ops row is not the binding limit (f) |
| R5 | The door row re-pins a frame or an UP wrap in an existing section | Unmeasured here; the F1 commit lists every re-pin and its cause |
| R6 | Tone: the moment must stay all-ages and implied | Hearts, a fade and a card only; no other text or art; checked by eye on sheet 3 before F3 lands |
| R7 | Golden drift from family code running in a home without a family | The `hm_live` and `fam_on` guards; no `rnd()` while empty; 12.1 |
| R8 | A crowded room: embers overlap furniture and each other | Depth draw and x-ray as for Wick; embers pass through each other; the cap of 3 |
| R9 | Needs saved at /100 lose precision across a reload | Up to 99 of 10,000 per need, which is not visible in the bars |
| R10 | `menu_v` is full once INVITE is added | A later door verb needs a larger array, and an index costs about the array's bytes / 8 per access |

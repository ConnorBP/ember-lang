# plan_CART3_WARMLINGS: WARMLINGS (a swap-and-merge puzzle cart with friends who live on the board) for Ember Pocket

Status: implementation spec, 2026-12-11. Wave 1 is built and embedded (`41c9a7c`). The wave 2 design (tutorials
in 3.8, streets 2 and 3 in 3.7, budgets in 2.8, the save migration in 2.6) was added on branch `p4/warm2` the same
day. This document is **the contract** for the third Ember Pocket game cart.
It builds on `docs/planning/plan_RETRO_CONSOLE.md` (**RC** below) and follows the shape of
`docs/planning/plan_CART2_LIFESIM.md` (**CART2** below; "CART2 2.12" means section 2.12 of that plan). Plain
numbers such as "2.9" mean sections of this plan. Every RC and CART2 rule about carts stays in force unless a
section here changes it.

**The request.** The user asked for a third cart: "a Bejewled / candy crush merging game but on retro console with
a cute unique ember theme. Put a focus on prize awards, maybe cute characters or something. Really gamify it."
It must be original: genre mechanics only (swap to match, cascades, merging), never the names, characters, art,
sounds, level layouts, special-piece names or UI of Bejeweled, Candy Crush or any other game (1.3).

Paths written `$SCRATCH/...` are the author's local scratch folder, which is not in the repository. Repo root
(`REPO/` below): the root of this repository. **HARD RULE: never run `arch -x86_64` or any x86_64 binary.**

**Rules for every wave (binding).** Work only in the cart's own worktree, on the wave's branch (`p4/cart3` for wave 1,
`p4/warm2` for wave 2). Commit small, as
each piece finishes; stage by path; never stage `.claude/`; never `git stash`. Never rebuild or commit
`web/console/ember_console.js` or `web/console/ember_console_js.js` (the integrator rebuilds them after each wave). Test the
cart source by feeding it to copies of the committed modules from node (6.1). No page checks (`sprite_check`,
`music_check`, `phone_check`, `files_check`, `page_check`) and no Browser pane: they run at landing. The cart joins
the embedded list only at landing, in a commit of its own (7).

**Evidence (read-only; it may vanish on a reboot, so every number that matters is copied into this plan).**
`P = $SCRATCH/p4_cart3/proto`:

- `P/proto.tmpl.ember` and `P/gen.py` (`python3 -I gen.py proto.tmpl.ember out.ember NAME=VALUE ...` expands the
  zero arrays and replaces pinned `const` lines); `P/proto.ember` (the playable prototype), `P/proto_bot.ember`
  (`BOT_TRACE = 1`), `P/proto_dead.ember` (`BOT_TRACE = 1`, `DEAD_EVERY = 5`), `P/proto_n7.ember` (7x7 of 14 px),
  `P/proto_fall.ember` (`RISE = 0`).
- `P/ep.cjs` (loads a module the RC 2.15 way, PNG writer), `P/run.cjs` (scripted input and frames), `P/bot.cjs`
  (the external bot, 6.2), `P/bench.cjs` (compile and swap times), `P/sheet.py` (contact sheets),
  `P/probe/*.ember` (unit-cost probes), `P/saves/saveprobe.ember` and `P/saves/saveprobe.cjs` (2.6), `P/soak.txt`.
- Frames in `$SCRATCH/p4_cart3/renders/`: `p0/f00120.png` (the opening board), `bot_sheet.png` (eight frames of bot
  play: callouts, specials, friends growing and glowing, pops), `compare_sizes.png` (8x8 of 12 px, 7x7 of 14 px and
  classic falling, the same seed and tick).

**Measured on the prototype** (copies of the committed modules from `f3ce5d8`; node 26.5.0 and 20.18.1 on arm64;
the machine was shared, so each timing row gives the 1-minute load average; unit counts are exact):

| What | Result |
|---|---|
| Compile records | none on either module (the diag text is empty; no warnings) |
| Compiled size | prototype 4,648 code ops, 901 literal bytes (LAST EMBER 3,692 / 3,250, HOMEFIRE 32,626 / 19,488 for scale) |
| Compile, warm minimum of 5, FORCE_COLD load / identical hot swap (load 5.8 to 6.5) | node 26 wasm EH 14.0 / 10.1 ms; node 26 wasm2js 46.5 / 37.7; node 20 wasm EH 24.1 / 24.2; node 20 wasm2js 72.4 / 51.6. Same runs: LAST EMBER 16.5 / 8.5, 42.1 / 34.1, 31.6 / 20.0, 72.0 / 48.6; HOMEFIRE 61.8 / 61.1, 207.8 / 192.1, 165.5 / 156.5, 324.1 / 284.1 |
| `@entry` | 19,276 units (sprites, the board fill and the first move scan) |
| Units per tick, bot play, 36,000 ticks (10 min), 603 moves, 51 of them swaps with no match (load 9.4) | mean 22,603; peak 104,013 on a settle tick (a long cascade plus the move scan); every other tick at most 71,053 |
| Same with a dead board forced every 5th move (109 stirs) | mean 22,421; peak 139,422 (the full move scan of a dead board); other ticks at most 71,959 |
| Units per tick, no input (a settled board) | 15,553 after the draw-loop rule of 5.4 (21,176 before it) |
| ms per tick under the bot, mean / worst | node 26 wasm EH 0.33-0.36 / 4-8 (load 6.4-9.4); node 26 wasm2js 1.48-1.51 / 15-37 (load 6.3); node 20 wasm EH 0.55 / 7 (load 6.5); node 20 wasm2js 6.17 / 38 (load 6.5) |
| Reference, same machine, wasm2js (load 7.9 to 20) | HOMEFIRE `home`: node 20 4.86 ms per tick, node 26 1.68; LAST EMBER `std`: node 20 2.70, node 26 0.86. Node 20 wasm2js runs about 3-4x node 26 on every cart; CART2 2.12's ms rows were measured on node 26 |
| Unit costs (probes) | a loop iteration about 12 units; a `u8[64]` read about 11; an `spr` call about 25 plus pixels / 16; a `rect` about 33; `cls` 1,447; a call about 7 plus the callee's whole static body (a never-taken 6-statement branch in the callee added 47 units per call) |
| Determinism | two runs with the same seed and input give the same frame hashes every 6,000 ticks and the same score sequence; wasm EH and wasm2js give identical hashes (the dead-board run: `55560720` at 6,000, `43211f01` at 12,000 on both) |
| Bot invariants | 0 failures in 72,000 ticks: no standing run after a settle, the cart's hint is always a legal swap, every settled board has a move, a stir happens only on a board with no move (all 109), a swap with no match leaves the board and the score unchanged (all 101) |
| Saves (2.6) | the planned layout uses slots 0..53 and 63; every word is in 0..2^31-1; a full write of the main block costs 2,251 units, of the suspended board 7,495; `save(s, 2^31)` stores 2147483647, `save(s, -5)` stores -5, `save(64, v)` is ignored and `load(64)` is 0; a one-bit change in either block fails that block's checksum only; identical on both modules |

---

## 0. Contents

1. Overview: what ships, choosing the concept, originality, decisions
2. Pinned interfaces: the cart id, cell encoding, board rules, the bot channel and test hooks, the board PRNG, the
   save layout, tunable constants, cart limits
3. The game: fiction, the board, specials, friends, blockers, the prize loop with numbers, levels and goals
   (streets 2 and 3 in 3.7), tutorials (3.8)
4. Screens and controls (d-pad and touch)
5. Art, sound, code structure and performance rules
6. Tests
7. Waves and the landing commit
8. Risks and mitigations
9. Decisions for the user
10. Deferred
11. Results (filled in at each wave)

---

## 1. Overview

### 1.1 What ships

**WARMLINGS** (`console/carts/warmlings.ember`; cart id and page key `warmlings`; title `WARMLINGS`): an original
swap-and-merge puzzle game. On the coldest night of the year the warmlings, tiny ember critters, have gone to sleep in
the sooty hearths of Cinder Close. Swap treats to make lines of three, watch them pop and the rest drift **up** in the
heat while new treats bubble up from the hearth, and feed the friends who live on the board: a friend who is caught
in a match eats it and grows, Tiny to Plump to Glowing, and a Glowing friend fires its own trick. Light every house
on the lane, wake new friends at the Sleepovers, open play-warmed Parcels, fill an album of keepsakes (three
duplicates merge into an aglow one), and grow each friend's hearts until the Long Night Parade.

No new natives, no core change, no page change. One cart file, one test file, one guide section, and the landing
commit of 7.

### 1.2 Choosing the concept

Three concepts were judged for fun on a handheld, originality, cuteness, the strength of the prize loop, and fit to
160x144 and a d-pad:

| | WARMLINGS (characters first) | CINDERPOP (reward loop first) | CRACKLE HOLLOW (mechanic twist) |
|---|---|---|---|
| Core twist | friends live on the board and grow by eating matches; tricks fire where they stand | gravity reversed: heat rises, soot sinks; an upward Bellows, a climbing Sky Lantern, a melting Potbelly | a heat layer under the pieces, spread by wind; wildfire waves |
| Fun on a handheld | high: every match can feed a friend, so where they stand is the strategy | high: the updraft makes "match high or low" a new choice | medium: deep, but a second hidden layer per cell is hard to read in 12 px cells |
| Cute | highest: six named friends, three sizes each, a Sleepover per street | medium: a cast beside the board | low: the cast is mostly UI |
| Prize loop | hearts, Cuddle Time, Star of the Night, Parcels, a wish list | strongest: play-warmed boxes, an album with duplicate-to-aglow merges, pity, nights not days, banked streaks | boxes, keepsakes, letters |
| Risk | dressing up friends before a level sits near a known friends-with-outfits game | two currencies plus a tier track is heavy for one cart | readability |

**Base: WARMLINGS.** It answers "cute characters" and "merging" most directly. **Grafted from CINDERPOP:** the
updraft (pieces rise; decision 9.2), its three specials (BELLOWS, POTBELLY, SKY LANTERN), play-warmed Parcels, the
keepsake album with duplicate merges, pity, nights instead of days, and the banked streak. **Grafted from CRACKLE
HOLLOW:** leftover moves paid off the board, and the SELECT hint. **Dropped:** the outfit wardrobe and picking
favourites before a level (too near a known game, 1.3), the heat layer (readability), and the second currency and
the 40-tier track (one currency is enough for one cart).

### 1.3 Originality constraint (binding; checked at every wave's done-when and again at landing)

WARMLINGS uses genre mechanics only: swapping neighbours to make lines of three or more, cascades, special pieces
made by longer matches, blockers, move limits, goals and a star-style rating. Not allowed anywhere in the cart, its
comments, the guide section, test names or commit text:

- the names or marks Candy, Crush, Bejeweled (and "Bejewled"), King, PopCap, Saga, Sugar, Tiffi, Odus, Yeti;
  special-piece names of those games (striped, wrapped, color bomb, colour bomb, hypercube, flame gem, star gem,
  supernova, jelly, licorice, frosting) and their callouts (sweet, tasty, delicious, divine, excellent, awesome,
  spectacular, extraordinary, unbelievable);
- a winding level path, lives or energy, a timer that gates play, a "buy more moves" offer when a level is lost,
  board specials fired by leftover moves at the end of a level, friends picked before a level, outfits that change a
  friend's power;
- copied art, sounds or level layouts from any game.

**Known neighbours, and the rules that keep WARMLINGS apart from them (binding):**

- *Friends that grow by being fed and then fire* resemble the frog of Candy Crush Saga. Pinned: no friend's trick is
  a 3x3 clear around itself; friends are never picked up and placed; a friend never changes kind. What is ours:
  three visible sizes, firing in place on their own, and a named cast with voices. Also pinned: no friend's trick
  creates a special piece (a trick of the Saga games' friends does); specials come only from the player's merges.
- *Pieces that rise, with new ones entering from below* is the soda level of Candy Crush Soda Saga. Ours: the whole
  board, themed as heat, with the hearth strip, a BELLOWS that blows upward and soot that sinks against the draft.
  Never tint the rising area purple and never draw a liquid surface line.
- *A piece that climbs one row each move* is Bejeweled 3's Butterflies mode. Pinned: a SKY LANTERN only ever exists
  because the player made it; reaching the top is always a reward; nothing waits at the top and no loss is tied to a
  climbing piece; the lantern is never drawn with wings; Lulu, the moth friend, never gets a climbing rule.
- *Boosters bought with a soft currency* are everywhere, and four are famous: the Lollipop Hammer of Candy Crush Saga
  (smash the piece you tap), its Striped Brush (turn a chosen piece into a line special), its Free Switch (swap two
  neighbours without spending a move) and Extra Moves. Ours (3.6) are built on this cart's own systems and echo none
  of them: WARM MILK, KETTLE and HEARTH BREATH. Pinned: no booster removes, swaps or moves a piece; none creates a
  special piece or turns one piece into another; none adds, refunds or saves a move. A swap that still has to make a
  match is a bought move, so it counts as a Free Switch. SNUGGLE, a swap without a move cost, was dropped after
  review round 4 for that reason; a fourth booster needs its name and effect searched first and the search recorded
  here.
- *Lantern-lit maps with colour-charged heroines* exist ("Lantern Alley: Match 3"), hence the lane is called Cinder
  Close. Pinned: nothing on the lane is a lantern lit by Glints, and the lane never shows a row of lanterns to
  fill; Glints light the windows of the house they were earned in, and a finished page hangs that friend's keepsake
  in a window, never a lantern. Nothing is drawn as a dark fuzzy ball with large white eyes (the soot sprites of Studio Ghibli films): Puff
  is a smoke puff, kindlings are grey bundles, soot clumps are ash.
- *A hearth fire character who eats logs* is Calcifer (Howl's Moving Castle, Studio Ghibli). Pinned: no friend is drawn
  with flame arms; no friend eats logs or coal from a grate on screen (treats are eaten only through board matches); no
  friend lives in, powers or moves a house; Pip keeps dot eyes.
- *Creatures freed by floating up a rising board and collected at the top* are the bubble bears of Candy Crush Soda
  Saga. Pinned: no creature or piece is carried up the board to be collected at the top; WAKE counts the wake in the
  cell; the Sleepover friend wakes in place.
- *Win-streak boosters handed out at the start of a level* are Royal Match's Butler's Gift, Township's Chef's Gift and
  Goodwill Tiles' Master's Streak. Pinned: no character hands the Kindle streak over as a gift and there is no gift box;
  the tiers place only this cart's own specials on the board, with no pre-level booster pick; a loss drops one tier and
  never resets from the top tier; the +2 moves tier is never sold for Buttons.
- *A sparkling recoloured collectible called "a shiny"* is the Pokemon series' word, and other games use it too. Our
  merged keepsake is called AGLOW (searched in review round 5: no game or collectible variant of that name); the code
  names `shiny[]` and `KS_SHINY` stay, the save layout does not change.
- *Combo and special names:* STOVE BLOOM replaced BIG BAKE, the title of a baking competition show (found in review
  round 5). STOKED STOVE, tried first, already named BELLOWS + POTBELLY. Stove Bloom was searched as a title of any
  work, not only games, with no hit.
- *A piece that is held in place and freed by a match through it* is a genre-wide blocker: Candy Crush Saga's
  Liquorice Lock and Marmalade, Homescapes' ice and chains, Farm Heroes' frozen pieces. Frost (3.5) is pinned apart:
  it always holds a piece and never sits on an empty cell; it thaws only from a run through the piece or a blast on
  it, never from a match beside it; it never spreads; at most two layers; it is drawn as rime in the cell's
  corners, never as a lock, a chain, a cage, a swirl or a band across the piece. Pinned in review round 8: thick
  frost adds a TIDE box inset one pixel inside the cell edge, with no bars across the piece and the middle clear; a
  search found no game whose blocker is a framed cell, and the inset box in TIDE differs from the cursor's
  FROST/MIST box one pixel outside the cell edge. "Frosting" is banned (it names a
  Saga blocker); the player-facing word is "frost", and the MELT goal reads `THAW 6 FROST` on screen.
- *TOASTIE* (searched, wave 2 design): a character called "Toasty" (also "Toastie"), a bread-loaf pet, is in
  MultiVersus, and "Toasty!" is a famous Mortal Kombat easter egg. Pinned: TOASTIE stays a treat (a toasted
  marshmallow), never a character, a callout or a voice line, never bread, and the word "toasty" is never shown.
  Renaming it is decision 9.11.
- *Chimney Tops* (street 3) is a real trail in the Great Smoky Mountains and a phrase in a well-known song; no game
  or level of that name was found. It stays a street name only, never a title, a tune name or a sung line.
- *A board clear made by swapping two of the strongest specials* is genre-level (the double colour-clear of the
  Saga games). Pinned in review round 7: LANTERN NIGHT is not a whole-board clear. It lifts only the treats of the
  two lanterns' kinds, grows every friend one size and warms the sleepers next to a lifted treat, so there is no sparkle
  burst, no whole-board flash and nothing that clears everything. (Round 6 pinned a lantern-rise look for the
  board clear; the cart drew the plain pop rings instead, so the effect changed rather than the look.)
- *Tutorials* in the genre walk the player with a guide character, a pointing hand and a dimmed board that allows
  one move. Ours (3.8) has no hand pointer, no dimmed board, no forced move and no mascot speech bubble: a caption
  sits in the hearth strip, a blinking corner bracket marks a move, and any legal move still plays. Every caption is
  this plan's own wording (3.8).
- *Collect-N goals* are genre-wide ("orders" in the Saga games). GATHER and MELT are our names; neither was found as
  a goal name in a match-3 game.
- Searched for the wave 2 design, none found as a game, a level, a special or a booster: Lantern Night, Chimney
  Draft, Stoked Stove, Warm Row, Flare (as a special), Kindling Wood, Tick It Off, a bespectacled character named
  Curl. Nearest: "Out of Chimney", an indie game whose smoke hero escapes a chimney (no shared names or mechanics).
  Puff, Pip and Wick are common words that other works also use (for example the song "Puff the Magic Dragon");
  pinned: Puff is never a dragon and never sings.
- Searched for the wave 3 design (2026-12-12), none found as a game, a level, a move or a booster: WARM WINGS (nearby:
  Pokemon's Gale Wings ability, Fire Emblem Heroes' Soaring Wings; pinned: it is only her warming rule, never a speed
  or priority effect), HUSHABY HILL (nearby: "Hush Baby", "Hushabye Bay", the lullaby "Hushabye Mountain"; pinned: it
  is never "Hushabye Mountain" and the street has no song of that name), EMBER BRIDGE (an unrelated studio and
  Kena: Bridge of Spirits), "SO GLOWY" as a catchphrase, a "soot clump" blocker, and a sneeze as a booster (nearby:
  the bubble game Sneezies, whose sneezing powder is unrelated; pinned: Puff's SNEEZE is only her trick and never
  a powder or a chain reaction). MOONBEAM, round 1's trick for Lulu, sat next to Lunala's Moongeist Beam and is
  dropped: Lulu has no moon, crescent or lunar trick anywhere. Her keepsake is a glass dewdrop and a wing charm.
  Lulu (League of Legends' Fae Sorceress), Frosmoth (an ice moth) and Volcarona (a six-winged sun moth) are
  neighbours; pinned (3.10): Lulu is a round lantern moth with two soft wings and two feathery antennae, no six
  wings, no ice body, no hat, no staff and no fairy.
  The soot clump sits next to Bejeweled 3's Butterflies, which rise a row a move, are matched by colour to free
  them, and a spider at the top ends the game; ours sinks, is never matched by colour or freed, has no wings, no
  face and no eyes, and nothing waits at the bottom or ends, costs or threatens anything.
- Searched for the Basket, the helpers and the decorations (2026-12-12 and 2026-12-13), none found as a game, a shop, a
  booster or a line of dialogue: GRANNY'S BASKET and Granny Grate (nearby: a farm match-3 game titled "Granny's Farm";
  "Granny" the horror game; pinned: Granny is never scary, her flame has no face or voice, and she is never fed logs
  on screen), the helper names WARM MILK, KETTLE and HEARTH BREATH (nearby: Pokemon's Moomoo Milk, Tamagotchi's milk
  bottle, Homescapes' Kettlebell booster, Candy Crush Saga's Moon Struck; pinned: WARM MILK is always a mug, KETTLE
  never removes or clears anything, HEARTH BREATH never clears pieces and holds back only new pieces of one kind
  for 3 moves), the decoration names WOODPILE, MITTEN LINE, BIRD FEEDER, DOOR WREATHS, SLED, BENCH AND BLANKET, ROOF
  CAT and FLOWER BOX (plain household words; Animal Crossing has a "Snow Folks" set, Disney Dreamlight Valley has
  flower boxes and benches; pinned: no snow figure, no lights, no lantern), and Granny's four lines (`WHAT CAN I FIND
  YOU?`, `THERE YOU ARE, DEAR.`, `SAVE A FEW MORE BUTTONS.`, `YOU HAVE PLENTY, DEAR.`) and the Basket's state lines.
  They are plain phrases, not names; no game's wording is copied. Nothing in the Basket asks anything of a child: a
  too-dear item only gets a kind line, nothing is lost, and no helper is ever needed to win a house.
- Searched for the helpers' captions (2026-12-13): the pause menu's HELPERS, the armed prompt `A PICKS, B STOPS`, the
  reason lines `NOT DURING A TIP`, `ONE OF EACH HELPER PER HOUSE`, `NONE LEFT. GRANNY HAS MORE`, `EVERY FRIEND IS
  GLOWING` and `NO SLEEPY ONES ON THIS BOARD`, and the opened Parcel's `+1 <NAME>`. None found as a game, a menu item
  or a message; the nearest were match-3 help pages (a pause button with restart, quit and continue; boosters placed
  at the bottom of the screen) and generic booster pages. HELPERS is a generic word. They are plain phrases, not
  names, no game's wording is copied, and a refused helper only says why in a kind line and costs nothing.
- Searched for the suspended board's captions (2026-12-13): CARRY ON, NEW BOARD, LEFT OFF: n MOVES LEFT, NEW BOARD?
  THIS ONE GOES. and A HERE ENDS THE BOARD AT NO. n. None found as a game, a title or a button label in a match-3
  game; the nearest are plain pause menus (restart, quit, continue) and save-for-later help pages. They are plain
  phrases, not names, and no game's wording is copied. Nothing about the board waiting asks anything of a child: no
  clock, no cost, no loss beyond the board position.
- Searched for the screen tips (2026-12-13): the nine two-line captions of T22 to T30 (`GRANNY GRATE SELLS HELPERS FOR
  BUTTONS. USE ONE FROM PAUSE.`, `NIGHT FALLS! YOUR FRIENDS MADE WISHES. B ON THE LANE SHOWS THEM.`, `PICK A FRIEND WITH
  A. WARM MILK GROWS IT ONE SIZE, NO TRICK.`, `KETTLE! EVERY SLEEPY ONE IS ROSY. ONE MORE MATCH BESIDE ONE WAKES IT.`,
  `PICK A TREAT WITH A. FOR 3 MOVES, NO NEW ONES OF ITS KIND BUBBLE UP.`, `LANE THINGS YOU BUY STAND THERE. A ON ONE YOU
  OWN SHOWS OR HIDES IT.`, `ALL THREE WISHES: A CANDLE! SEVEN CANDLES BRING A STAR PARCEL.`, `A NEW NIGHT! A WISH NOT DONE
  YET STAYS ONE MORE NIGHT TO FINISH.`, `YOUR BOARD WAITED FOR YOU. A CARRIES ON; START IS A NEW BOARD.`). None found as a
  message, a tip or a line of dialogue in any game; the nearest were a Steam game titled "Night Falls" (a social
  deduction game with no wishes), generic grow-and-shrink puzzle games, and a bakery game's market lane where helpers
  are hired by letter. They are plain instructions built from our own words (Granny Grate, helpers, Buttons, candles,
  Parcels, wishes), not names; no game's wording is copied. A screen tip only teaches, never asks anything of a child,
  has no clock that costs anything (it goes away by itself after ten seconds), and a dismissed tip is never lost
  progress.
- Searched for the wave 3 tune (2026-12-13): `knitpurl`, the tune's name, written the way the Music panel writes a tune
  name. Nothing found as a game, a tune or a title; only knitting terms, a Portland yarn shop's pattern source and
  teaching pages. A tune's name shows only in the Music panel, never in the game. The wave 3 sprites (Lulu, Granny Grate,
  the two keepsakes, the candle, the clump and the three helper icons) add no player-visible name; 5.1 draws them
  within the pins recorded above (the neighbours to avoid stay Frosmoth, Volcarona, Lunala, League of Legends' Lulu,
  Bejeweled 3's Butterflies and Tamagotchi's milk bottle).
- Searched for nights, wishes and candles (2026-12-12 and 2026-12-13), none found as a game, a message or a mechanic:
  WISH LIST, `NAME: WISH DONE!`, STAR PARCEL and the candles (nearby: The Sims 3's Wishes panel with its Lifetime Wish
  and Lifetime Happiness points; Pokemon's move Wish, which Jirachi learns; Pokemon Cafe ReMix's customer orders;
  Pokemon GO's seven stamps and its breakthrough; a promotional "Starlight Parcel" of Neverwinter; a mobile "Wish
  Match" game; an itch.io game whose candle wishes pick the colours of guests, with no list, no pay and no Parcel;
  pinned: a wish is a friend's own wish, never an order or a customer, and it never recruits a friend; candles come
  from finished wish lists, never from days, logins or stamps, and are never a breakthrough; there is no lifetime
  wish, no wish points and no wish-granting star creature; a star Parcel is never sold or given for logging in and is
  never an encounter). The 22 wish lines (A ROARING CHAIN, ZIGZAG TWICE, FEED ME 6 TIMES, POP 30 SPARKS, MAKE 4
  BELLOWS, MAKE 2 POTBELLIES, BIG YAWN TWICE, SCRUB 12 SOOT, POP 30 COALNUTS, FIRE 3 BELLOWS, TICK IT OFF TWICE, POP
  30 TWIGS, LIGHT 2 WITH 4 MOVES LEFT, FEED FRIENDS 15 TIMES, SNEEZE TWICE, POP 30 PUFFBALLS, THAW 8 FROST, WAKE 6
  KINDLINGS, WARM WINGS TWICE, POP 30 GLASSBEADS, WARM 6 KINDLINGS and 6 FRIEND TRICKS) and the Wish List's lines (`ALL
  3: A CANDLE AND A RIBBON PARCEL`, `7 CANDLES: A STAR PARCEL`, `A PARCEL WAITS FOR A MANTEL SPOT`, `TRY NO. n`, `NIGHT
  n`): a search for a ROARING CHAIN combo in match-3 games and one for a MAKE 4 BELLOWS objective found nothing (the
  nearest: chain-reaction boosters in Royal Chain and Chain 3!, and the bellows puzzles of The Incredible Machine).
  They are plain phrases built from our own words (treats, specials and tricks), not names; no game's wording is
  copied. Nothing on the Wish List asks anything of a child: no clock, no cost, no loss; an unfinished wish only
  stays one more night and then goes.

Required for wave 3: a clump is never matched by colour, never freed, and never ends or threatens anything; Lulu has
no moon; the clump has no wings, no face and no eyes; WARM MILK is a mug; HEARTH BREATH never clears pieces, is never
picked before a house and never lasts a whole house; Granny's flame has no face or voice and she is never fed logs on
screen; no decoration is a snow figure or a string of lights; a wish is never an order or a customer and never
recruits a friend; candles are never days, stamps or a breakthrough, and a star Parcel is never an encounter.

Required: our own fiction and names (WARMLINGS, Cinder Close and its five streets, the six friends of 3.4, treats,
BELLOWS, POTBELLY, SKY LANTERN, AGLOW, Glints, Buttons, Parcels, Cuddle Time, Star of the Night, the Sleepover, the Wish
List, Hearth Night, the Long Night Parade, the callouts COSY, SNUG, CRACKLING, ROARING and HEARTWARMING), the
friends who live on the board, a side-on lane of houses instead of a path, and no lives.

The gate (wave done-when): `grep -niwE 'cand(y|ies)|crush(es|ed|ing)?|bejewell?ed|bejewled|popcaps?|sagas?|sugar(s|y)?|tiffi|odus|striped|wrapped|hypercubes?|supernovas?|jell(y|ies)|licorice|frostings?|delicious|divine|tasty|excellent|awesome|spectacular|extraordinary|unbelievable' console/carts/warmlings.ember docs/guide/40-console/00-ember-pocket.md console/tests/warmlings_test.cjs`
prints nothing, and so does `grep -niE 'colou?r bomb|flame gem|star gem|lollipop|free switch|soda saga|butterfl(y|ies)|lantern alley|ghibli|soot sprites?|calcifer|bubble bears?|butler.s gift|chef.s gift|liquorice|marmalade|toasty'` over the same three files (wave 2 adds the last three; the test's halves and its fixtures gain them too). The test file
joins its own banned words from halves, so a plain grep never finds them there; `warmlings_test.cjs` section 2 runs the
same patterns over all three files on every run. `KING`, `SWEET` and `YETI` are checked by eye (English words a comment
might use innocently).

### 1.4 Decisions (one line of why each)

| Topic | Decision | Why |
|---|---|---|
| Name and id | WARMLINGS, stem `warmlings` (pinned, 2.1) | names the cast; no game of that name was found (the nearest, "Warlings", is a different kind of game); the stem becomes the page's key, so it never changes |
| Board | 8x8 cells of 12 px, 96x96 at (4, 24) | the genre's usual size; 12 px holds a 10x10 treat with a 1 px gap; proven in the prototype frames |
| Gravity | the updraft: pieces rise and new ones bubble up from the hearth at the bottom (decision 9.2) | heat rises: on theme, and it gives the specials their meaning (a Bellows blows up, a Sky Lantern climbs) |
| Friends | live on the board as pieces of their favourite treat; eat matches to grow; never popped | the request's "cute characters" and "merging" in one rule |
| Moves | a move limit per house, no lives, no energy, no timers | a loss costs only a streak tier; the console has no clock |
| Prize spine | Glints per house, hearts per friend, play-warmed Parcels, a keepsake album with aglow merges, one currency (Buttons) | many small prizes every minute, a collection over weeks, and no clock needed |
| Randomness | the board uses its own PRNG seeded at a house start; cosmetics use `rnd()` | a suspended board resumes exactly; reloading cannot reroll a prize |
| Saves | main block 0..25 with its checksum in 63; a suspended board in 26..53 with its own magic and checksum; 54..62 free for remixes | a damaged suspend never costs the main save (measured, 2.6) |
| Natives | none added | the prototype needs nothing new |
| Size | far below HOMEFIRE: wave 1 at most 16,000 ops; wave 2 at most 19,500 ops and 14,000 literal bytes; wave 3 at most 29,000 ops and 15,000 literal bytes (26,600 before the scoreboard overlay, raised 2026-12-21); the final cap 30,400 ops and 24,000 literal bytes (28,000 before, raised 2026-12-21; decision 9.9) | the user's yes; HOMEFIRE is 36,641 ops and 19,878 literal bytes, and 28,000 ops compile in about 240 ms on node 26 wasm2js (2.8) |

---

## 2. Pinned interfaces

### 2.1 The cart

- File `console/carts/warmlings.ember`; the stem `warmlings` is the cart id, the saves key
  (`ember-pocket:v1:saves:warmlings`) and the prefs value. **Never rename it** after its first commit: a rename
  orphans every player's saves.
- At landing it is appended to the embedded list as index 3 (after `homefire`), so the indices of the shipped
  carts do not change.
- ASCII, LF line endings, canonical sprite blocks (CART2 4.G.6; `ide_sprite_test` gates every `.ember` in
  `console/carts/` as soon as the file lands), `// @tune` blocks written as the Music panel writes them.

### 2.2 Cell encoding (pinned between the cart and its tests)

Two `u8[64]` arrays, index `c = y * 8 + x`, row 0 at the top (the ceiling the pieces rise to):

- `bd[c]`, the piece: bits 0-2 kind (0 empty, 1 SPARK, 2 COALNUT, 3 TWIG, 4 PUFFBALL, 5 GLASSBEAD, 6 TOASTIE,
  7 a non-treat), bits 3-4 for kinds 1..6 the special (0 none, 1 BELLOWS, 2 POTBELLY, 3 SKY LANTERN) and for kind 7
  what it is (0 a kindling, 1 the Sleepover friend, 2 a sinking soot clump), bits 5-6 for kinds 1..6 the friend size
  (0 a plain treat, 1 Tiny, 2 Plump, 3 Glowing; a friend is never a special). A friend is a piece whose kind is its
  favourite treat, so there is at most one friend of each kind and the kind names the friend (3.4). The Sleepover
  friend's name comes from the house data.
- `ly[c]`, the cell: bits 0-1 soot layers (0..2), bits 2-3 frost (0 none, 1 frost, 2 thick frost), bit 4 hole (not
  part of the board), bit 5 a kindling's or the Sleepover friend's warmth (0 grey, 1 rosy; one more step wakes it),
  bits 6-7 reserved (always 0, so a trace row stays below 2^63).

A piece is **matchable** when its kind is 1..6 (friends and specials match as their kind; frost does not stop a
match). It is **movable** (it can be swapped and it rises) when it is matchable and its cell has no frost. Kindlings,
the Sleepover friend, frozen pieces and holes are **fixed**: the updraft passes them (2.3). A soot clump is not
matchable and not movable; it sinks one row at the end of every move (3.5).

Wave 2 (the cart's `soot_layers` array is `ly`): frost is set only on a cell whose piece is a treat, a friend or a
special when the house starts, never on a hole or a fixed cell; a hole has `bd` 0 and `ly` bit 4, so every test for
"an empty cell to fill" must also test bit 4 (in wave 1 `bd` 0 always meant a cell to refill).

**Save code of a cell** (2.6; 10 bits): a 6-bit piece code + soot layers x64 + frost x256. Piece code: 0 empty;
1..24 a treat, `(kind - 1) * 4 + special + 1`; 25..42 a friend, `24 + (kind - 1) * 3 + size`; 43 and 44 a kindling
grey and rosy; 45 and 46 the Sleepover friend grey and rosy; 47 a soot clump; 48..63 unused. Holes are rebuilt from
the house data.

### 2.3 Board rules (pinned; wave 1 implements every rule except frost, holes and combos, which wave 2 adds)

1. **Swap.** The cursor's piece and a 4-neighbour swap when both are movable. Two specials always play: the swap
   is a combo (3.3), spends a move, and fires both as one, centred on the cell the lifted special lands on; any run
   the swap also makes resolves after the combo, in the cascade. Otherwise, if neither ends in a run of 3+ of one
   matchable kind, they swap back and no move is spent. A frozen special cannot be swapped, so it never combos; it
   still fires when a run or a blast reaches it.
2. **Runs.** Every horizontal and vertical run of 3+ is found at once; a cell in a row run and a column run is
   *crossed*.
3. **Specials form** on one cell of the run, chosen in this order: a crossed plain cell, the swapped cell, the run's
   middle, the first plain cell. A run of 5+ makes a SKY LANTERN; else a crossed run makes a POTBELLY; else a run of
   4 makes a BELLOWS. The new special keeps the run's kind. A friend never becomes a special.
4. **Friends eat.** A friend in a run, or next to a run (4-neighbour), grows one size (one per resolve step,
   however many runs reach it). A friend
   that would grow past Glowing fires its trick (3.4) where it stands, gains 10 heart points, and returns to Tiny.
   Nothing ever pops a friend.
5. **Specials fire** when a run or a blast reaches them, until none is left (at most 8 passes): BELLOWS blasts its
   column from itself up to the ceiling; POTBELLY melts its 3x3 into its own kind (plain, movable, unmarked pieces
   only; nothing pops) and scrubs one soot layer there; SKY LANTERN blasts every matchable piece of its kind at or
   below its row.
6. **Pop.** Every marked cell that is not a friend is emptied; each popped or blasted cell scrubs one soot layer;
   a kindling or the Sleepover friend next to a run (4-neighbour) or to a blast warms one step per resolve step; a
   frozen piece in a run or a blast thaws one step (thick frost becomes frost, frost becomes none; the piece stays);
   a soot clump in or next to a run or a blast is scrubbed away (it scores as soot). A match beside a frozen piece
   does not thaw it. MELT counts thaw steps (thick frost gives two); GATHER counts popped or blasted treats and
   specials of its kind (friends never pop, so they never count).
7. **Rise.** In each column, the non-fixed pieces move to the highest free non-fixed cells in order; new pieces
   fill the cells left at the bottom and enter from below the board. A woken kindling leaves its cell at once in a
   puff of sparks; the woken Sleepover friend becomes a Tiny friend in its cell (3.5). A frozen piece stays where it
   is (it is fixed, so `settle_column` treats it as a kindling); a hole is never filled and is not a free cell, and
   pieces rising past it are drawn crossing the gap.
8. **Cascade.** Steps 2-7 repeat while runs exist; each repeat is one link of the chain.
9. **End of the move.** Once, after the cascade: every SKY LANTERN on the top row lifts off (it fires, and the chain
   continues), else every SKY LANTERN climbs one row (it swaps with the piece above when that piece is movable and
   not a lantern). Wave 2: "the top row" and "above" skip gaps: a lantern lifts off from its column's highest
   cell that is not a gap (houses 13, 18, 23, 27 and 28 have gaps in row 0), and climbs to the next cell up that is
   not a gap; then every soot clump sinks one row (it swaps with the piece below when that piece is movable; on
   the bottom row it stays). Then the move scan runs.
10. **No move.** A move is a swap of two movable pieces that makes a run, or a swap of two neighbouring movable
    specials (wave 2: `find_move`, the hint, the stir condition and the test's JS copy of these rules all count
    special pairs, and the test's swap-with-no-match generator never picks one). If no move exists, the board **stirs**: one shuffle of the movable pieces per tick until there
    is no standing run and at least one move; the stir re-places the movable pieces cell by cell, skipping any piece that would complete a run, so the first try nearly always works; if a refill is still needed it replaces plain treats only (friends, specials and fixed cells stay, and a bot check proves it).

### 2.4 Bot channel and test hooks (pinned lines; the tests patch them the way `patchPinned` in `console/tests/console_abi_test.cjs` does)

Each pinned line occurs once, alone on its line, near the top of the cart:

| Line (shipped value) | Test value | Effect |
|---|---|---|
| `const BOT_TRACE: i64 = 0;` | `1` | the trace protocol below |
| `const DEAD_EVERY: i64 = 0;` | `5` | every 5th move the settled board is replaced by the dead pattern `kind = (x + 2y) % 5 + 1` (no standing run, no move), so the stir runs |
| `const START_HOUSE: i64 = 0;` | `0..49` | a new game starts at that house with every earlier house cleared (1 Glint each) |
| `const ANIM: i64 = 1;` | `1` | durations are multiplied by `ANIM` (kept at 1 by the tests; a remixer can slow the board) |
| `const TIPS: i64 = 1;` (wave 2) | `0`, except 6.2 section 13 | 1 shows the tips and sightings of 3.8 on first plays; 0 never shows them (every other section patches 0: the bot's move queue starts with B, which ends a tip, and a scripted board would replace the seeded board the hashes pin) |

Since review round 7 the instrumentation is not in the shipped cart: `trace_board`, `trace_tip`, `trace_loaded`,
`trace_end` and `dead_board_hook` are empty one-line functions there, and the test's `patched()` splices their bodies
in (each stub line occurs once, alone on its line) when it sets `BOT_TRACE` to 1. The size gate measures the shipped
cart, so about 300 ops of test channel no longer count against it.

**Trace protocol** (`trace` and `tracen` lines in the console log, read through `_ec_log_ptr` and `_ec_log_len`,
which both committed modules export; the test calls `_ec_log_clear` after every tick, because the log holds
8,192 bytes):

- After every settle: `S`, score, moves left, goal 1 left, goal 2 left, 8 piece rows, 8 cell rows, cursor
  (`x + 8 * y`), hint (`a * 64 + b`, or -1), and since round 9 the tip pointer (same coding, -1 for none) and the
  running tip (-1 for none): 25 lines. A piece row is `sum(bd[c] * 128^x)`; a cell row is
  `sum(ly[c] * 256^x)`. Rows pass 2^53, so the JS side parses them with `BigInt` (the prototype's bot does).
- Before a stir: `R` and the same 24 lines for the dead board.
- At the end of a house: `E`, won (1 or 0), Glints, score, Buttons earned, moves left, house (0 to 39).
- When a Parcel opens: `P`, wrap (1..4), Buttons, keepsake (0..35, or -1), shiny made (0 or 1).
- Wave 2, when a tip or sighting changes step (3.8): `T`, then `tip * 10000 + step * 100 + event` (a sighting is tip
  15 + its number; step 99 means it ended: B, the last caption timed out, or the house ended). The bot already
  skips lines it does not know, so these 2-line records need no bot change.
- Wave 3 (`tip_bit`): the tip number in a `T` record is `tip_bit(t) = t < 15 ? t : t + 6`, so `T` records are
  `tip_bit(t) * 10000 + step * 100 + event`. Sightings stay 150000..209999 and T15 is 210000 onward. The tests treat
  `code < 150000 || code >= 210000` as a tip record and 150000..209999 as a sighting. A tip's seen bit is its
  `tip_bit` in slot 23 for T0..T14; T15 is seen in slot 1's flags (bit 6 of the 8-bit flags, so bit 26 of the slot),
  because slot 23's bit 21 is the migration bit of 2.6 and its bits 22..30 are the screen tips. Wave 3 adds two more
  records, `N` for screen tips and `W` for wishes, with the features that write them. An `N` record is
  `screen tip number * 100 + event` (event 0: it shows; event 99: it was marked seen, by B or by its 600 ticks); no `T`
  record ever carries a screen tip, and a screen tip dropped by a mode change leaves no record.

### 2.5 Board PRNG

`g_rng` (31 bits) drives every board decision (fills, refills, stirs, Curl's random picks). At a house start it is
seeded from `rnd(2147483647)`; it is saved in the suspended board. Cosmetics (sparks, shake, chatter) use `rnd()`.
Parcel contents use a separate roll seeded from the Parcel's serial and the game's salt (2.6; wave 3 adds the night
counter), so a reload cannot change what is inside; wave 3 adds roll 5 (does this Parcel hold a helper) and roll 6 (which one). A tip's scripted board (3.8) sets `g_rng` to the tip's pinned
`TIP_SEED` instead, so the refills of a first play are the same for every player and the tip's later steps are
proven reachable.

### 2.6 Save layout, version 1 (pinned)

Every slot holds a non-negative value below 2^31. One field group per slot; no field crosses a slot.

| Slot | Content |
|---|---|
| 0 | `WL_MAGIC + WL_VERSION` (`WL_MAGIC` = 1464598528) |
| 1 | houses cleared (6 bits) + befriended friends (6 bits) x64 + tutorial step (4) x4096 + music volume (4) x65536 + flags (8) x1048576 (bits 0..5: album page complete, one per friend; bit 6, wave 3: T15 seen, `T15_SEEN`) |
| 2..4 | Glints: 15 houses per slot, 2 bits each (0 = not cleared); houses 1..45 (houses 46..50 are in slot 24, wave 3) |
| 5 | Buttons (0..999,999) |
| 6 | Hearth Night best score |
| 7..12 | friends 1..6: heart points (12 bits) + Stars of the Night (8) x4096 + lifetime tricks (10) x1048576 |
| 13..18 | album pages 1..6: owned (6 bits) + shiny (6) x64 + duplicates (6 x 2 bits) x4096 |
| 19 | the mantel: 3 Parcels x (wrap 3 bits: 0 empty, 1 paper, 2 string, 3 ribbon, 4 star (wave 3; a wrap above 4 reads as empty, above 3 in wave 2); + warmth 7 bits), 10 bits each, the front one at bit 0 |
| 20 | Wish List (wave 3): 3 rows x 10 bits at bits 0, 10 and 20, each wish id + 1 (5 bits; 0 is an empty row) + progress (5 bits) x32; an id above `WISHES` reads as an empty row |
| 21 | night counter (12 bits) + houses since the night began (3) x4096 + candles (3) x32768 + pity (3, never above `PITY`) x262144 + streak (4) x2097152 + Parcels waiting for a mantel spot (2 bits: bit 0 the ribbon, bit 1 the star) x33554432 + rows carried over (3 bits, one per row) x134217728 |
| 22 | the Basket (wave 3): helpers, 3 kinds x 5 bits (at most 9 each) + lane decorations owned (8) x32768 + shown (8) x8388608 (masked by owned on load) |
| 23 | tips seen (wave 2, 3.8): tips T0..T14, one bit each (bits 0..14) + sightings GROW, TRICK, BELLOWS, POTBELLY, SKY LANTERN, COMBO (bits 15..20) + the migration bit (bit 21, 2.6; T15 is not here, it is seen in slot 1's flags) + the screen tips T22..T30 (wave 3, bits 22..30, `1 << t`); all 31 low bits are read |
| 24 | lifetime matches, capped at 2,097,151 (21 bits; never shown), plus the Glints of houses 46..50 at bits 21..30 (wave 3); read as `& 2097151`, and the Glints only when house 45 is lit, because a wave 2 save with more matches would otherwise light them |
| 25 | best chain (5 bits) + Parcel serial (20) x32 + Parcel salt (6) x33554432 |
| 26 | `SB_MAGIC` (1397882881) while a board is suspended, else 0 |
| 27 | house, 0..49 (6 bits) + moves left (6) x64 + score / 10, at most 65,535 (16) x4096 + HEARTH BREATH moves left (2) x268435456 + the house has ended (1) x1073741824 |
| 28 | hosts (6 bits, one per friend) + kindlings woken (4, at most 15) x64 + frost thawed (6, at most 63) x1024 + treats gathered (5, at most 31) x65536 + warmth gained (7, at most 127) x2097152 + helpers used this house (3 bits, one per kind) x268435456 |
| 29 | `g_rng` |
| 30 | the hosts' tricks this house, 3 x 5 bits (at most 31 each) + Buttons earned this house (7, at most 127) x32768 + best chain (5, at most 31) x4194304 + HEARTH BREATH's kind (3) x134217728 |
| 31..51 | cells 0..62, 3 per slot, 10 bits each: the save code of 2.2 (piece code 6 bits, soot layers 2 at x64, frost layers 2 at x256; a warm kindling or sleeper's code is one more than its cold one) |
| 52 | cell 63 (10 bits) + the hosts' heart points gained this house, 3 x 7 bits (at most 127 each) at x1024, x131072 and x16777216 |
| 53 | checksum of slots 26..52 |
| 54..62 | free for remixes (never written by WARMLINGS) |
| 63 | checksum of slots 0..25 |

Checksum: `c = (c * 31 + w[i]) & 2147483647` over the block (CART2 2.9). On load: a bad slot 0 or 63 starts a new game
(trace `save: not readable, starting new`); a bad suspend block is ignored (trace `save: suspended board not
readable`) and the house starts fresh. Writes go only on events (a house ends, a Parcel opens, a purchase, a wish
done, leaving a screen), and only words that changed.

The suspended board is written at a settle once a move is spent, at `P_END`, and when a helper is spent. Its first
write costs about 31,800 units (measured at house 24: the settle that keeps the board is 153,363 units against 121,606
with the write removed; the board's 28 words are the ones written); later writes change fewer words. Nothing writes
between a move's swap and its settle. Slot 26 is cleared when the house ends, when the waiting board is closed, or at
a new game.

**Wave 2 keeps version 1 (no version bump).** Every field wave 2 adds lives in bits that version 1 always wrote as 0
and never read: slot 23 (tips) and, for wave 3, slot 22 (the Basket, re-planned from 4 boosters to the 3 that 3.6
keeps, with the decorations moved in from slot 23). The Glints of houses 11 to 30 sit in slots 2 and 3, which
version 1 already reads and writes for 45 houses; wave 3 keeps houses 46 to 50 in slot 24 (`glints: i64[50]`). `load_all` masks every field on read (HOMEFIRE's rule), so a
version-1 save loads into wave 2 with all its progress, and `WL_VERSION` stays 1. Rules:

- A tip counts as seen when its bit is set. Bit 21 of slot 23 says the save has been through this rule: `load_all`
  on a save without it (every wave-1 save) sets the bits of the tips whose houses have Glints
  (`glints[TIP_HOUSE[t]] > 0`) and then bit 21, so a player who cleared houses in wave 1 never sees those houses'
  tips (decision 9.10), while a tip that ended quietly (3.8 step 6) runs again on the next play of its house even
  after the house has Glints. A new game starts with bit 21 set (slot 23 = 2^21), and the next save writes the
  migrated word. A sighting counts as seen when its bit is set or its tip counts as seen.
- Wave 3's screen tips T22..T30 are bits 22..30 of slot 23 (`1 << t`). `load_all` keeps all 31 low bits of slot 23
  (`sv[23] & 2147483647`; the wave 2 mask of 22 bits would drop the screen tips on every reload) and tests the
  migration with a bit test, `(tips_seen & TIPS_MIGRATED) == 0`.
- Version 1 read on a later cart: the shipped wave-1 cart (`41c9a7c`) ignores slots 22 and 23 when it loads
  (measured: the fixture below with slot 22 = 2^31 - 1 and slot 23 = 2^21 - 1 and its checksum fixed loads into the
  wave-1 cart with the same lane line, `L 7 347 1 0`, and 40 idle ticks write no word), and by its code (`save_word`
  returns 0 for them) its next save writes them as 0, so going back loses only the tip bits.
- A later layout that cannot fit in zero bits bumps `WL_VERSION` and adds a step in `load_all` that rewrites the old
  words before the masks run; the fixture below stays in 6.4 as the version-1 case.

**The version-1 fixture** (pinned for 6.4; a real save from the `41c9a7c` cart: a new game, then the goal bot,
seed 500 and bot seed 9, plays houses 1 to 7 on one save, wins all seven, and the lane comes up):

```
slots 0..25: 1464598529, 983111, 10682, 0, 0, 347, 0, 14680323, 0, 0, 0, 0, 0, 103, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
             212, 369098996
slots 26..62: 0           slot 63: 2043844625
```

Decoded: houses cleared 7; friends 1 (Pip); music volume 15; flags 0; Glints by house `2232122` then 0; Buttons
347; Pip 259 heart points, 0 Stars of the Night, 14 lifetime tricks; Pip's album page owns 39 (bits) with 1 aglow;
the mantel is empty; pity 0; lifetime matches 212; best chain 20, Parcel serial 7, salt 11; slots 6, 20, 22 and 23
are 0; the checksum is right. Wave 2 must read it as: 7 houses lit with those Glints, tips T0 to T6 seen (their
houses have Glints), T7 and later not seen, the GROW, TRICK, BELLOWS and POTBELLY sightings seen through T1, T3, T5
and T6 (SKY LANTERN and COMBO not), slot 23 still 0 as loaded (the migration of 2.6 sets its bits in memory; the first save writes them), and the lane opens at house 8.

**The wave 2 fixtures** (pinned for 6.4; a real save written by the wave 2 cart under the test's `--campaign` run, seed
500 and bot seed 9, with `START_HOUSE` patched so every earlier house has a Glint; Coalby hosted houses but was never
befriended, an edge worth keeping for the loader):

```
W2A slots 0..25: 1464598529, 983383, 357913941, 22229, 0, 229, 0, 11555104, 9437323, 13635793, 0, 0, 0, 8209, 0, 4,
                 0, 0, 0, 65, 0, 0, 0, 0, 413, 369098923
    slots 26..62: 0          slot 63: 367060613
W2B = W2A with slot 23 = 2097151 (every wave 2 tip and sighting) and slot 21 = 524288 (pity 2); slot 63: 1242096324
```

Decoded: 23 houses cleared; friends Pip and Curl; music volume 15; Glints of houses 1..23 (3 at house 19, 2 at house
20, 1 elsewhere); 229 Buttons; heart points Pip 288, Coalby 139, Curl 209, Puff 0 and Stars of the Night 5, 0, 1, 0;
the mantel holds one paper Parcel with warmth 8 (65); lifetime matches 413; best chain 11; Parcel serial 5, salt 11.
Wave 3 reads both with everything they hold: the lane line is `23 229 5 1`, and loading plus 40 title ticks write no
word. The first lane entry writes slots 20, 21, 23 and 63 and nothing else: night 1 begins (slot 21 = 1 for W2A,
524289 for W2B, which keeps its pity), and slot 23 gains the migration bit (W2A: bit 21 and T0..T13, the tips of its
houses that have Glints, 2,113,535; W2B: 4,194,303). Both fixtures lack bit 21 of slot 23, which is why slot 23 is
written; a save that has already been through the migration writes only slots 20, 21 and 63.

### 2.7 Tunable constants (top of the cart, `const`, so a hot swap applies them)

| Name | Default | Meaning |
|---|---|---|
| `KINDS_EARLY`, `KINDS_LATE` | 5, 6 | treat kinds in streets 1-2 and 3-4 (wave 1 reads only `KINDS_EARLY`; wave 2 picks by street) |
| `SWAP_T`, `POP_T`, `RISE_MAX` | 6, 12, 6 | swap ticks, pop ticks, top rise speed (px per tick; it starts at 1 and gains 1 per tick) |
| `STIR_TRIES` | 6 | shuffles before a refill |
| `HINT_IDLE` | 600 | ticks without input before the hint wiggles (0 turns it off) |
| `PTS_POP`, `PTS_SPECIAL`, `PTS_GROW`, `PTS_TRICK`, `PTS_WAKE`, `PTS_SOOT`, `PTS_HUG` | 10, 60, 30, 150, 200, 20, 400 | score; a pop scores `PTS_POP * min(link, 6)` (one lucky cascade cannot decide a house); `PTS_HUG` is the score of a leftover move and is at least what a played move earns |
| `LV_LEFT2`, `LV_LEFT3` | per house (7 to 10 and 9 to 14 in street 1) | the moves left for 2 and 3 Glints; set from the goal-reading bot's moves left among its wins (about its p50 and p85), so Glints follow how early a house is finished and holding a move back never helps |
| `HEART_AT` | `[10, 50, 120, 240, 400]` | heart points for 1..5 hearts (a 12-house campaign reaches 5 hearts around its end for most seeds) |
| `HP_TRICK`, `HP_GROW`, `HP_HUG`, `HP_STAR`, `HP_WISH` | 10, 1, 1, 20, 15 | heart points |
| `WARM_AT` | `[12, 24, 40, 60]` | warmth steps (one per run and per chain link) to warm a paper, string, ribbon and star Parcel |
| `WRAP_BUTTONS[4]`, `WRAP_SPREAD[4]` (wave 3) | 100, 1 | the star Parcel pays exactly 100 Buttons (the other Parcels add a roll below their spread); it always holds a new keepsake (the pity path; with none left, the duplicate and bonus Pip paths) and a helper (`WRAP_BOOSTER[4]` 100) |
| `WARM_PER_HOUSE`, `WARM_MANTEL_FULL` | 8, 8 | warmth a won house adds to the front Parcel; warmth a Parcel adds when the mantel is full |
| `END_HOLD` | 45 | ticks the board stays up after the last goal is met or the last move is played (HOUSE LIT! or THE FIRE DIMS shows on it) |
| `PITY` | 3 | Parcels without a new keepsake before one is guaranteed (the counter stops there) |
| `NIGHT_HOUSES`, `WISH_OPEN_HOUSE` | 3, 2 | houses won before the lane entry begins a new night; the index of the house whose first light begins night 1 (house 3) |
| `WISHES`, `WISH_BUTTONS`, `STAR_CANDLES` | 22, 10, 7 | wishes in the table (ids 1..22 in a row; wave 4 adds Granny's), Buttons a done wish pays, candles that make a star Parcel |
| `PTS_COMBO` (wave 2) | 180 | score of a combo, on top of what it pops |
| `TIP_LOOK`, `TIP_AFTER` (wave 2) | 24, 600 | ticks the board holds on a tip's event while the highlight blinks; idle ticks the last caption of a tip stays up (the clock stops while the board moves; the next swap or B ends it sooner) |
| `TIP_PATIENCE` (wave 2) | 4 | moves a tip step waits for its event before the tip ends without being marked seen (3.8; following the pointer, no step of a street-1 tip takes more than 3) |
| `MOVE_TRIES` (wave 2) | 24 | swaps a tip's pointer search tries for the step's event before it gives up for that settle (3.8 step 5; 16 fails the street-1 pointer test on T8, a search of every legal swap passes the tick budget on T6 house 7; each try scans only the lines through the swapped cells) |
| `HOUSES` (wave 3) | 50 | houses in the game; every `LV_` table, `WISH_FITS` and `WISH_HELPS` has this many entries, and the Glint, lane and tip code that counts houses reads it |
| `WRAP_BUTTONS[5]`, `WRAP_SPREAD[5]`, `WRAP_CHANCE[5]`, `WRAP_BOOSTER[5]` (wave 3) | `[0, 10, 20, 40, 100]`, `[1, 11, 21, 21, 1]`, `[0, 30, 60, 100, 100]`, `[0, 10, 20, 40, 100]` | by wrap (none, paper, string, ribbon, star): the Buttons a Parcel holds, the spread added to them, the chance of a new keepsake (`PITY` Parcels without one guarantee it) and the chance of a helper in the Parcel |
| `PRICE[11]` (wave 3) | `[40, 40, 50, 160, 200, 240, 300, 360, 440, 520, 600]` | the Basket's prices: WARM MILK, KETTLE, HEARTH BREATH, then the eight decorations (2,820 in all) |
| `BOOST_MAX`, `BREATH_MOVES` (wave 3) | 9, 3 | the most of one helper a player holds (a Parcel's helper stops there, and the Basket says so); moves HEARTH BREATH keeps a kind away |
| `SCREEN_TIP_TICKS` (wave 3) | 600 | ticks a screen tip's plate is drawn before it counts as seen (3.8; the tick count stops while paused) |

The generated tables are `WISH_FITS` and `WISH_HELPS` (50 entries each: for every house, which wishes the house helps
and which fit the first unlit house and the two after it, 3.4.3). The in-repo test regenerates them: its wishes
section recomputes both from the cart's own `LV_` tables (the soot, frost, hole, sleeper, clump and host masks) and
prints the right `const` lines when the cart's differ, so after any `LV_` change the test's output is pasted into the
cart. The prototype's `v2/tables.py` is not in the repo.

### 2.8 Cart limits (pinned; each wave measures, landing re-measures)

| Limit | Value | How measured |
|---|---|---|
| Compiled size | wave 1 at most 16,000 ops and 16,000 literal bytes (measured 15,902 and 6,289 after review round 5; raised from 12,000 because the board, lane, results, saves and music landed together); wave 2 at most **19,500 ops and 14,000 literal bytes** (estimate below; it was 17,000 and 17,000 before the tutorials joined the wave); wave 3 at most **29,000 ops and 15,000 literal bytes** (26,600 until the scoreboard overlay, 2026-12-21); the final cap **30,400 ops and 24,000 literal bytes** (28,000 until 2026-12-21; decision 9.9; HOMEFIRE today: 36,641 and 19,878) | `ec_stat(14)` and `ec_stat(15)` after a FORCE_COLD load on both modules |
| Literals per function | at most 28,000 bytes (the hard cap is 32,768) | zero records; sprites split over `load_sprites_board()`, `load_sprites_friends()`, `load_sprites_lane()` |
| Compile time, warm minimum of 5 | FORCE_COLD load and identical hot swap at most 100 ms on wasm EH (target 40) and 350 ms on wasm2js (target 150), node 26; node 20 recorded for information | `P/bench.cjs` on copies of both committed modules; re-run once on a quiet machine before failing |
| Units per `@on_tick` under the bot (6.2) | gate 500,000 (the console traps at 2,000,000; it was 1,000,000 until 2026-12-22); target peak 250,000, mean 40,000 | the bot's `units` line (prototype: 104,013 / 22,603; 139,422 with dead boards) |
| ms per tick under the bot, node 26 | wasm EH mean at most 1.0; wasm2js mean at most 4.0 and worst at most 100 | the bot's `ms/tick` line; node 20 recorded for information (6.2 ms on wasm2js for the prototype, 4.9 for HOMEFIRE) |
| `@entry` | at most 2,000,000 units | `ec_stat(13)` |
| Sprite slots | at most 56 used (5.1); 60..63 free for creators | count of `sprite(` ids |
| Save slots | 0..53 and 63; 54..62 never written | 6.4 |

**Wave 2 budget estimate** (bottom-up, from the per-function costs of the `41c9a7c` cart measured by compiling it
with one function removed at a time, and from probes on copies of the committed modules):

| Part | Ops | Literal bytes | Basis |
|---|---|---|---|
| Tips (3.8): engine, event hooks, caption box, pointer scan, TIPS book, goal-card replay; minus `draw_tip` (278 ops, 641 bytes) | +950 | +2,500 | 37 two-line captions as one `switch` of `text("a\nb")` cases measured at about 11 ops each (an `if` chain cost twice the ops); the tip tables are `const i64` arrays, which cost 0 ops and 0 literal bytes |
| 30 houses (the `LV_` tables grow from 10 to 30 entries, house names, street names) | +150 | +400 | const arrays are free; the names are text |
| Frost and thick frost (movable, thaw, draw, MELT) | +250 | +150 | |
| Holes (mask, rise, refill, draw) | +100 | 0 | |
| Combos (six effects, the swap rule, `find_move` pairs) | +500 | +150 | |
| TOASTIE and six kinds | +30 | +111 | one 10x10 sprite measured at +18 ops and +111 bytes |
| GATHER | +80 | +40 | |
| Curl and Puff (6 sprites, two tricks, voices, album pages, chatter) | +420 | +900 | `zigzag` 138 and `yawn` 64 ops for scale |
| The Sleepover for any friend, `snooze`, three host portraits | +50 | +350 | |
| **Total** | **about +2,500 (18,400 +-600)** | **about +4,600 (about 11,000)** | |

- Wave 3 measured at 26,298 ops on its prototype (about 26,365 with the remaining items, below); wave 4 has 1,400
  ops (decision 9.17).
- Compile time grows about linearly with ops. Warm minimum of 5, cold load / identical hot swap, on copies of the
  committed modules, machine load 8.8 to 9.8 (an upper bound): the wave-1 cart (15,902 ops), the same cart with
  twelve large functions copied under new names as a stand-in for wave 2 (19,301 ops, 6,828 literal bytes), and
  HOMEFIRE (36,641 ops):

| Node, module | wave 1 | stand-in, 19,301 ops | HOMEFIRE | Budget (2.8 row above) |
|---|---|---|---|---|
| 26, wasm EH | 35.8 / 37.3 ms | 40.4 / 41.7 | 80.7 / 81.6 | 100 |
| 26, wasm2js | 104.8 / 110.2 | 121.4 / 123.2 | 244.6 / 267.4 | 350 |
| 20, wasm EH | 93.7 / 96.7 | 117.8 / 121.6 | 205.7 / 210.2 | information |
| 20, wasm2js | 204.8 / 222.4 | 217.0 / 222.4 | 408.3 / 410.7 | information |

  At about 7 ms per 1,000 ops on node 26 wasm2js, 28,000 ops would compile in about 180 ms, inside the 350 ms gate (the
  wave 3 stand-in below normalizes to about 240 ms).
- Units per tick: the caption box adds about 600 a tick while it shows; the tip pointer scan about 12,000 a try, up
  to `MOVE_TRIES` tries on a settle where no move makes the step's event: such settles reach about 515,000 units
  (T8 house 10 after one off move; T5 and T6 about 360,000), and the tips test bounds them at 550,000;
  LANTERN NIGHT and TICK IT OFF about 15,000 each on the tick they fire. Expected under the bot: peak about
  130,000, mean about 35,000 (wave 1: 93,293 and 29,650), inside the 500,000 gate and the 250,000 / 40,000 targets.
- Sprite slots: wave 1 uses 26; wave 2 adds TOASTIE (5), Curl (15..17), Puff (18..20), the frost cap (31), the MELT
  icon (56) and four keepsake shapes for Curl's and Puff's pages (37..40): 13 more, 39 of 56. Tips draw existing sprites.
- `@entry`: unchanged (no new work at load; the tip tables are consts).

**Wave 3 budget (measured).** The wave 3 prototype was built one group of edits at a time on wave 2's cart, and every
row is the size of the prefix compiled with `ec_stat(14)` and `ec_stat(15)` (FORCE_COLD, the committed module). The
landed wave 2 base, re-measured at `7ba2636`, is **19,478 ops and 10,180 literal bytes**; the prototype's own base was
19,496 and 10,140. It moved by 18 ops, under the 100-op threshold at which the part-by-part table is rebuilt.

| Part | Ops | Literal bytes | What it holds |
|---|---|---|---|
| Wave 2 as built (prototype base) | 19,496 | 10,140 | |
| Round 1 prototype | 24,616 | 13,245 | The Basket, helpers, nights, wishes, the suspended board, street 4, screen tips, sprites, `knitpurl` |
| Street 5 | +110 | +12 | 50-entry `LV_` tables (0 ops); `HOUSES` 50; Glints of houses 41..50; `sleepover(h)`, `street_friend(h)`; the street name |
| Lane routing | -8 | 0 | every return to the lane calls `enter_lane` (3.4) |
| `tip_bit` and T15 | +44 | +132 | tip tables at 16 entries (0 ops), loops to 16, trace codes, two captions |
| Wishes v2 | +531 | -111 | 22 wishes; `WISH_FITS` and `WISH_HELPS`; the tiered min-hash roll; carry-over; `wish_text`; the Wish List's rewards; the card's wish lines |
| The Basket | +69 | +34 | state-dependent descriptions, the A label, prices, T27 from state |
| Helpers | +249 | +140 | the armed pick for WARM MILK and HEARTH BREATH; the reason line; the side-panel indicator |
| Screen tips | +718 (as built; the prototype's was +307) | +576 (as built; the prototype's was +7) | 600 ticks while drawn; the B rule; book pages; brackets; T22 from state |
| Saves and the card | +326 | +72 | save discipline; the queued pause; the breath count; keep after a move; `PIECE_OF`; `board_waits`; the resume guard; the card's question; the door |
| Friends and clumps | +54 | +18 | `trick_text`, the befriend layout, the hearth Button, clumps in `count_soot` |
| **Revised prototype** | **26,298** | **13,549** | |

Not yet in the prototype (estimated from neighbouring functions): the star Parcel's sparkle (+25 ops), the opened
Parcel's helper line (+10 ops, +5 bytes), the lane's hint line before night 1 (+15 ops, +20 bytes), a new game writing
slot 26 = 0 (+5), `load_all` accepting wrap 4 (+3), houses 46..50's Glints read only when house 45 is lit (+5), and the
real art (about +120 bytes). **Wave 3 at the end, estimated: about 26,365 ops and 13,700 literal bytes.**

The largest functions of the prototype: `draw_card` 555 ops, `roll_wishes` 330, `draw_basket` 309, `update_card` 284,
`resume_house` 268, `sb_word` 240, `wish_text` 214, `draw_wish_row` 210, `draw_boost_menu` 187. Measured by removing one
feature at a time, the cut candidates if a wave needs room: the card's wish lines 159 ops, street 5 110, the waiting
door's blink 43, the HEARTH BREATH indicator 39, screen-tip book pages 31, the clump's hearth Button 16.

**Gates and the re-split.** Wave 3 is gated at **29,000 ops and 15,000 literal bytes** (it was 26,600 before the Global Scoreboard overlay of
2026-12-21 added about 2,100 ops; decision 9.9). Wave 4 keeps 1,400 ops and 9,000 literal bytes, the final cap being
30,400 ops and 24,000 literal bytes (decision 9.9). Wave 4's own estimate, by part: Granny as a friend 300 ops, her four wishes 40, Hearth Night 700, its
tips 150 (about 1,190 of the 1,400); the Long Night Parade and `parade` 410, the kindle streak 250, the Glow-ups and
heart unlocks 250 and the light polish 150 do not fit, and wave 4 gives them up unless its own measured prototype has
room (decision 9.17). Wave 2's paper estimate undershot by about 1,100 ops, so wave 4 measures a prototype before it
commits to any part, and wave 4 re-measures this table before it starts.

**Wave 3 as built.** The cart's `ec_stat(14)` and `ec_stat(15)` after each cart commit of wave 3 (FORCE_COLD, the
committed module; the first row is the landed wave 2). The prototype's rows above are its own measurements, so the
steps below differ from them where the order of the edits did.

| Step | Ops | Literal bytes | What |
|---|---|---|---|
| Wave 2 landed (`7ba2636`) | 19,478 | 10,180 | |
| `tip_bit` | 19,527 (+49) | 10,180 | T15 numbered past the sightings; tip tables to 16 |
| Nothing writes mid-cascade | 19,578 (+51) | 10,180 | START waits for an idle board |
| `enter_lane` | 19,574 (-4) | 10,180 | every return to the lane goes through it |
| Street 4 | 20,074 (+500) | 10,782 (+602) | Ember Bridge, sinking soot, Lulu and WARM WINGS |
| T15 | 20,096 (+22) | 10,914 (+132) | the scripted tip for house 31 |
| Street 5 | 20,192 (+96) | 10,926 (+12) | houses 41 to 50 |
| Tuning, houses 31 to 50 | 20,192 | 10,926 | tables only |
| The kept board | 20,781 (+589) | 10,960 (+34) | kept after a move, credited when closed |
| Carry on | 21,411 (+630) | 11,085 (+125) | the card's CARRY ON and question, the title, the door |
| The Basket | 22,617 (+1,206) | 11,838 (+753) | Granny's Basket, eight decorations on the lane |
| Helpers | 23,521 (+904) | 11,996 (+158) | from the pause menu, armed picks, the indicator |
| Nights and wishes | 25,397 (+1,876) | 12,399 (+403) | nights, the Wish List, candles, the card's wish lines |
| The star Parcel | 25,477 (+80) | 12,399 | seven candles |
| Screen tips | 26,195 (+718) | 12,975 (+576) | T22..T30: 600 ticks, B, brackets, book pages |
| Art in the Sprite panel's layout | 26,195 | 12,975 | the art keeps its sizes |
| `knitpurl` | **26,231** (+36) | **13,622** (+647) | the Basket's and the album's tune |

Wave 3 is **369 ops and 1,378 literal bytes under its gate** of 26,600 and 15,000. The final cap of 28,000 ops and
24,000 literal bytes leaves 1,769 ops and 10,378 literal bytes of headroom for wave 4 (decision 17's split of 1,400
and 9,000 is unchanged). Compile time on the committed modules, warm minimum of 5 (a cold load and an identical hot
swap), machine load 2: node 26 wasm EH 45.8 ms and 45.9 ms against the 100 ms gate, wasm2js 122.9 ms and 123.8 ms
against 350 ms; node 20 (information) wasm EH 113.3 ms and 113.5 ms, wasm2js 206.1 ms and 207.0 ms.

Compile time of the prototype, cold minimum of 6, wasm EH, node 26, machine load 74 (an upper bound): wave 2 95.3 ms,
round 1 103.5, revised prototype 99.5; noise dominates the difference. A 28,088-op stand-in normalized to a quiet
machine compiled in about 70 ms (EH) and 240 ms (wasm2js), inside the 100 ms and 350 ms gates. The rule stands: re-run
on a quiet machine (load under 20) before failing, and record the load.

---

## 3. The game

### 3.1 Fiction and tone

- **Title:** WARMLINGS. Subtitle `A HEARTH FULL OF FRIENDS`.
- **Fiction:** it is the coldest night of the year on Cinder Close. The warmlings, ember critters no bigger than a
  thimble, have curled up asleep in the sooty hearths, and every window on the lane is dark. You stoke each hearth
  with treats: the friends wake, eat, grow warm and bright, and the house lights up. Wick, the little candle from
  HOMEFIRE, walks the lane and lights each house you clear (decision 9.5).
- **Tone:** warm against cold. Treats, friends and lit windows are the fire ramp; the night, soot and frost are
  blue-greys; TIDE is the one cool accent (glass beads, frost, Lulu).
- **Gentle by design:** no lives, energy or timers. Running out of moves dims the fire (`THE FIRE DIMS`); you keep
  every heart point and Button you earned and try again at once. The only cost is one streak tier (3.6).

### 3.2 The board

- 8x8 cells of 12 px at (4, 24); a 2 px DUSK frame; NIGHT and DUSK checker backing. Treats are 10x10 sprites drawn
  at the cell's corner + 1.
- **The updraft:** pieces rise to the top; new treats bubble up from the hearth strip under the board, starting
  slow and gaining speed (1 px per tick, +1 per tick, at most `RISE_MAX`).
- **Treats** (shape first, because the palette has few hues; the prototype frames show they read at 12 px):
  SPARK (a GLOW and SPARK four-point twinkle), COALNUT (a STEEL and SLATE lump with a FLAME and BLAZE crack),
  TWIG (a diagonal BLAZE and EMBER stick), PUFFBALL (a MIST and FOG smoke ring with a hole), GLASSBEAD (a TIDE
  teardrop with a FROST glint), TOASTIE (a FROST marshmallow with an AMBER toasted top; streets 3-4).
- **Callouts** by chain link, each a pentatonic step higher: 2 COSY, 3 SNUG, 4 CRACKLING, 5 ROARING, 6+
  HEARTWARMING, drawn over a VOID plate in the middle of the board for 50 ticks; from link 7 on the plate shows the link count (`HEARTWARMING x9`) and the pitch keeps rising. Each link from the third on drops a
  Button that flies to the counter.

### 3.3 Specials (made by merging: the run slides into the special's cell)

| Special | Made by | Fires when matched or blasted | Look |
|---|---|---|---|
| BELLOWS | a run of 4 | blasts its column from itself up to the ceiling: made low it clears most of a column, made high almost nothing | the treat with a little bellows badge (two SPARK up-arrows) |
| POTBELLY | crossed runs (L or T) | melts its 3x3 into its own kind (nothing pops; the next cascade is almost sure) and scrubs one soot layer there | the treat inside a FLAME stove ring with a BLAZE belly bar (the ring reads against both checker colours) |
| SKY LANTERN | a run of 5+ | blasts every piece of its kind at or below its row | an AMBER paper lantern tinted with the kind's colour |

The SKY LANTERN **climbs one row at the end of every move**; on the top row it lifts off by itself at the end of the
next move, clearing its kind from the whole board. Fire it early for less, or let it climb (2.3 item 9).

**Combos** (wave 2): swapping two movable specials fires both as one (2.3 rule 1), centred on the cell the lifted
special lands on; the pair always plays and spends a move, scores `PTS_COMBO` plus what it pops, and its name shows
on the callout plate for 50 ticks. The pause menu's TIPS book lists all six (3.8):

| Pair | Name | Effect |
|---|---|---|
| BELLOWS + BELLOWS | CHIMNEY DRAFT | three full columns (the swap's column and both neighbours), hearth to ceiling |
| BELLOWS + POTBELLY | STOKED STOVE | melts a 3-wide strip from the pot's row up to the ceiling into the pot's kind |
| POTBELLY + POTBELLY | STOVE BLOOM | melts the 5x5 into the kind; friends inside grow one size |
| SKY LANTERN + BELLOWS | FLARE | blasts the lantern's column, then lifts its kind from the whole board |
| SKY LANTERN + POTBELLY | WARM ROW | melts the lantern's row into the pot's kind, then lifts that kind |
| SKY LANTERN + SKY LANTERN | LANTERN NIGHT | lifts every treat of both lanterns' kinds; every friend grows one size; sleepers next to a lifted treat warm one step |

### 3.4 The friends (the warmlings)

Each friend is a piece of its favourite treat. A run through it or next to it feeds it (it grows: Tiny 8x8, Plump 10x10,
Glowing 10x10 with a happy face, a pulsing glow ring and `light(100)`). Feeding a Glowing friend fires its trick and
shrinks it back to Tiny. Friends rise like treats, so they gather near the mantel; tricks reach down into the board.
Their portraits are the Plump sprite at double size. Each has a four-note motif played on its trick.

| # | Friend | Treat | Look | Voice | Trick (hearts 3 upgrade) |
|---|---|---|---|---|---|
| 1 | **Pip** | SPARK | a hiccuping spark with dot eyes and a four-point spark tuft; GLOW and AMBER | "AGAIN!" | ZIGZAG: a bolt zigzags down from Pip to the hearth, popping 6 treats (8) |
| 2 | **Coalby** | COALNUT | a grumpy-sweet coal lump whose glowing crack widens when he is happy, with two AMBER eyes in all three sizes (so he never reads as a coal treat, which has none), with a 1 px MIST highlight on the top-left arc only (no grey ring, so he never reads as a PUFFBALL) and the COALNUT's lumpy silhouette; STEEL, SLATE, FLAME | "HMPH. NICE." | BIG YAWN: stretches across his row, pops it and scrubs its soot (then the rows above and below too) |
| 3 | **Curl** | TWIG | a wood-shaving curl with 2 px spectacles, a nervous list-maker; BLAZE and EMBER (one palette step darker than Pip, and a curl silhouette, so the two never read alike) | "NOTED!" | TICK IT OFF: pops the treat nearest him of every kind on the board (two of each) |
| 4 | **Puff** | PUFFBALL | a shy smoke puff with a curl of smoke on top and small dot eyes; MIST and FOG | "...ACHOO" | SNEEZE: scrubs every soot layer and thaws every frost in the 5x5 (7x7) |
| 5 | **Lulu** | GLASSBEAD | a dreamy lantern moth, a round TIDE body, a FROST face with dot eyes, two soft AMBER-edged wings and feathery antennae; no moon, no crescent | "SO GLOWY" | WARM WINGS: warms the farthest grey or rosy kindling or sleeper two steps (a grey one wakes; ties go to the first in cell order); with none, her column pops as a blast does (both neighbours' columns too at 3 hearts) |
| 6 | **Granny Grate** | TOASTIE | a tiny iron stove in a shawl who runs the Basket; STEEL with a FLAME belly | "EAT UP, DEARS" | STOKE: every friend grows one size (and fires if Glowing) |

Pip is there from the first house. Coalby, Curl, Puff and Lulu join at the Sleepovers of streets 1 to 4. Granny Grate
joins when every house on the lane is lit (any Glints) and hosts Hearth Night.

**Who is on the board:** each house's data names its hosts (1 to 3 befriended friends); they start Tiny on random
cells of their kind. There is no picking before a level. A Sleepover has at most two hosts, so the friend who wakes
there takes the third portrait; a replay of a Sleepover seats its hosts without the friend it befriended, who sleeps
on the board again (wave 1 hard-codes this for Coalby; wave 2 takes the friend from the street: Coalby, Curl, Puff,
Lulu for streets 1 to 4). Wave 1 draws each portrait with its `TRICKS n` line under it, 30 px apart from y 34, so a
third would cover the Parcel at y 107. With three hosts the trick count moves beside the portrait, under the hearts
(`x3` at x + 24, y + 10), and the pitch drops to 24 (y 34, 58, 82): the third portrait ends at y 102.

### 3.5 Blockers and sleepers

- **Soot** (wave 1): one or two layers on a cell (smudged bricks under the piece). A pop or blast on the cell scrubs a
  layer. It blocks nothing. Goal SWEEP.
- **Kindlings** (wave 1): sleeping baby embers, grey 8x8 bundles fixed in their cells (the updraft passes them). A
  run next to one or a blast next to it warms it a step (grey; rosy, an AMBER rim with two FLAME blush pixels under the eyes and a grey body; awake); awake, it leaves its cell at once in a
  puff of sparks (it is counted there, never carried up to be collected). Goal WAKE.
- **The Sleepover friend** (wave 1): the street's new friend asleep and sooty, a 10x10 grey bundle with `Zz`. Two
  warm steps wake it; it becomes a Tiny friend; grow it to Glowing and fire its trick once to befriend it.
- **Frost** (wave 2): a frozen piece hangs in place and cannot be swapped; it still matches. A run through it or a
  blast on it thaws it (it stays). Thick frost (streets 3-4) takes two. Goal MELT (shown as `THAW 6 FROST`). Drawn
  as rime: the frost cap sprite (31) puts FROST and MIST ticks in the four corners of the cell over the piece; thick
  frost adds a TIDE box inset one pixel inside the cell edge. It never covers the piece's middle, so the kind always reads (1.3
  pins the rest).
- **Holes** (wave 2): cells outside the board, for shaped houses (masks in 3.7). The updraft passes them: pieces
  below a hole rise through it to the next cell above. Drawn as the frame colour (DUSK) with no checker and no
  piece; a rising piece is drawn crossing it. Nothing is ever placed in a hole: no soot, frost, kindling or sleeper.
- **Sinking soot** (wave 3, streets 4 and 5): a soot clump, a fixed piece (kind 7, sub 2, save code 47) that is not
  matchable and not movable. After the lanterns climb, each clump whose cell below holds a movable piece swaps with it
  (bottom rows first, once a move); on the hearth row, above a fixed cell or above a hole it stays. Exactly what warms
  a kindling scrubs it: a run, a blast or a trick in a neighbouring cell or in itself (Puff's sneeze makes no marks,
  so it does not). A scrub leaves an empty cell, scores 20 points, lowers the soot count and, on the hearth row,
  drops a Button. SWEEP counts a clump as one layer. It never blocks a move, ends a house or costs anything.

### 3.6 The prize loop (numbers are defaults; the bot tunes them, 6.3)

**Every few seconds (the board):**

- Pops, rising treats, callouts and their rising pitch; a Button drops for each chain link from the third on.
- A friend grows with a squash and a white flash; a Glowing friend glows; a trick plays the friend's motif, shakes
  the camera (`camera()`), and for a ROARING or longer chain the backlight dips to 85 and surges back.
- Specials form with a merge slide; a SKY LANTERN visibly climbs every move.

**Every house (2 to 3 minutes, 18 to 30 moves):** the results screen, one beat per A press (B skips the animation):

1. **Glints:** 1 for meeting the goals, 2 with the house's `LV_LEFT2` moves left, 3 with its `LV_LEFT3` (the screen
   shows both numbers).
   The house's windows light on the lane, brighter for each Glint (best result kept).
2. **Cuddle Time:** each leftover move becomes a friend hopping out of the board to hug Wick: `PTS_HUG` points
   (they no longer decide the Glints), 1 heart point to that friend (round-robin over the hosts), and a Button.
   Nothing fires on the board. `PTS_HUG` is at least what a played move earns (400), so finishing early never costs
   points either.
3. **Star of the Night:** the host with the most tricks this house (ties: most growth) gets a rosette and 20 heart
   points (a house with more than one host only).
4. **A Parcel** drops onto the mantel: paper (1 Glint), string (2), ribbon (3). The mantel holds 3; a fourth adds
   `WARM_MANTEL_FULL` warmth to the front Parcel instead.
5. **Wish ticks** (wave 3) and the hearts each host gained since the house began (the snapshot is taken at its start,
   so growth and tricks count), with a heart pop and a chime for each new heart, and at 3 hearts the line `PIP: 3
   HEARTS! ZIGZAG GROWS`. The friend woken in a Sleepover is a host from the moment he wakes, so he appears here.
   A tap of A during an animated beat finishes it; the next tap moves on (B finishes it too).

**Parcels open by play, not by time:** the front Parcel on the mantel warms one step per run, plus one per chain link you make in any house (cascades
included; a move of a 3-link chain warms 3 steps);
and each house won adds `WARM_PER_HOUSE`; at `WARM_AT` (paper 12, string 24, ribbon 40, star 60) it is warm and opens on the next results screen or from the
mantel with three A taps, each shaking harder. Contents (the roll of 2.5):

| Wrap | Buttons | Keepsake | Helper (wave 3) |
|---|---|---|---|
| paper | 10-20 | 30% | 10% |
| string | 20-40 | 60% | 20% |
| ribbon | 40-60 | 100% | 40% |
| star (7 candles, wave 3) | 100 | a new one, always | 100% |

A Parcel whose roll gives no keepsake adds a bonus duplicate pip to a keepsake the player owns (three merge into an
aglow one), so every opening moves the album. Buttons flown to the counter on the board (one per chain link from the third
on, counted under MOVES) are the same Buttons the results screen adds up.

**Keepsakes and the album:** 36 keepsakes, six per friend (each friend's page has two shapes in three tints). Only
befriended friends' keepsakes drop. A duplicate goes into the page's merge slot; **three duplicates merge** into
the aglow version (GLOW and SPARK, a sparkle) with its own little ceremony. **Pity:** after `PITY` Parcels in a row
with no new keepsake, the next keepsake is new. A finished page hangs that friend's keepsake in a window of the lane
(a doorstep charm) and pays 50 Buttons.

**Hearts:** heart points per friend: growth +1, trick +10, hug +1, Star of the Night +20, a wish of theirs +15.
Hearts at 10, 50, 120, 240, 400 points. Hearts 1: befriended (the Sleepover sets 10). Hearts 2: more chatter.
Hearts 3: their trick's upgrade (3.4). Hearts 4: their tune plays on their own houses. Hearts 5: the Glow-up, a golden
`pal()` look on the board, the lane and the album. All six at 5 hearts: the Long Night Parade (wave 4).

**Buttons** (the one currency): chain links, hugs, Parcels, wishes, finished pages. Spent in Granny Grate's
**Basket** (wave 3): WARM MILK (a friend you pick below Glowing grows a size, 40); KETTLE (every grey kindling and
sleeper turns rosy, 40); HEARTH BREATH (for 3 moves no new ones of a kind you pick, 50). These are used from the pause
menu's HELPERS, one of each per house, never during a tip. WARM MILK and HEARTH BREATH arm a pick (`A PICKS, B STOPS`;
START pauses with it still armed); WARM MILK grows the friend with no trick and no points, HEARTH BREATH holds the kind
back from every refill for the next 3 moves (the count drops once per spent move), KETTLE acts at once and wakes
nothing. Each is spent at the pick and the board is kept at once. A Parcel can hold one (paper 10%, string 20%, ribbon
40%, star 100%). Also eight lane decorations (160 to 600, 2,820 in all). Bought moves do not exist; the kindle streak
already gives +2 moves at tier 5.

**Nights, not days** (wave 3; the console has no clock): `enter_lane()` begins a new night when it is due: night 1
once house 3 has a Glint, then once `NIGHT_HOUSES` houses were won since the last one began (the count rises at a won
house's results). Every way back to the lane goes through `enter_lane()`, so a due night begins whichever screen the
player returns from, and a night begun is saved at once (slots 20, 21 and 63). Each night draws a **Wish List** of 3
wishes from a table of 22 (wave 4 adds Granny's), voiced by befriended friends and opened by a house (`COALBY: FIRE 3
BELLOWS`, `PIP: A ROARING CHAIN`, `CURL: LIGHT 2 WITH 4 MOVES LEFT`).

- **The roll** is a tiered min-hash over the open wishes (the speaker is a friend and the wish's house has a Glint),
  seeded by the night counter and the save's salt so a reload cannot reroll it. An empty row takes the wish with the
  lowest key `tier * 2^31 + hash(night, salt, row * 32 + wish)`, where the tier adds 4 if the wish does not fit the
  first unlit house and the two after it (`WISH_FITS`; every wish fits once all houses are lit), 2 if it was on last
  night's list, and 1 if its speaker already has a row. A night's rows are therefore three different wishes, from
  three different friends when three are befriended, and rarely a repeat.
- **Carry-over.** A finished row is replaced at the next night. An unfinished row stays one night with its progress
  (marked in slot 21) and is replaced at the night after, so a wish never lasts longer than two nights and nothing is
  lost or counted against the player.
- **Counting** is by event code through `wish_count(code)`: the board's event codes (a growth is code 2 and also 20 plus
  its friend, a trick 3 and also 30 plus its friend, and so on), 40 plus the kind for each treat that pops (not a
  friend, not a frozen treat), 50 for a chain of 5, 52 for a won house with 4 moves left, 53 for a Parcel opened. A
  wish's progress is capped at its goal.
- **A wish done** pays `WISH_BUTTONS` Buttons and `HP_WISH` heart points to its speaker, plays the heart jingle and
  shows `NAME: WISH DONE!` on the board for 90 ticks; it is saved with the next settle. **All three done** pay a
  **candle** (up to `STAR_CANDLES`) and a ribbon Parcel: it goes on the mantel, or waits (slot 21's waiting bit) when
  the mantel is full, warming the front Parcel by `WARM_MANTEL_FULL` when one already waits; a waiting Parcel lands at
  the next opening. 7 candles make a star Parcel (the prize table above): it lands on the mantel with the ribbon, or
  waits (slot 21's second waiting bit) and lands at the next opening, and the candles go back to 0 only when it lands,
  so the Wish List shows seven while it waits. The star has the sprite's own gold and a SPARK pixel that moves round
  its box every 8 frames, on the mantel, in the lane's top bar and in the opening.

**Kindle streak** (wave 4): houses won in a row. 3: start with a BELLOWS on the board; 5: +2 moves; 8: start with a
SKY LANTERN. A loss drops one tier (8+ to 5, 5-7 to 3, 3-4 to 0), never to zero from the top.

### 3.7 Levels and goals

**Cinder Close:** five streets of ten houses, side-on (4.3). House 10 of each of streets 1 to 4 is its Sleepover; street 5 has none.

| Street | Kinds | Hosts | Sleepover wakes | New in the street |
|---|---|---|---|---|
| 1 Coal Cellar Row | 5 | Pip | Coalby | soot, kindlings, BELLOWS, POTBELLY, SKY LANTERN |
| 2 Kindling Wood | 5 | Pip, Coalby | Curl | frost, holes, combos |
| 3 Chimney Tops | 6 (TOASTIE) | + Curl | Puff | thick frost, GATHER |
| 4 Ember Bridge | 6 | + Puff | Lulu | sinking soot |
| 5 Hushaby Hill | 6 | Lulu in every house | none | nothing new; every blocker but frost in the finale |

Then: **Hearth Night** (Granny Grate joins; endless; 20 moves, +5 moves per 2,000 points; best score in slot 6;
a Parcel every 3,000 points) and the **Long Night Parade** (all six at 5 hearts; the friends parade the lane with
their keepsakes held high to the `parade` tune; replayable from the title).

**Goals** (one or two per house): SCORE (reach N points), SWEEP (scrub N soot layers), WAKE (wake N kindlings),
GROW (fire N tricks), MELT (thaw N frost, wave 2), GATHER (pop N of one kind, wave 2).

**House data** (const `i64` tables, one entry per house, read only when a house starts; wave 1 built them with 10
entries, wave 2 grows them to 30 and wave 3 to 50): `LV_MOVES`; `LV_GOAL_A` and `LV_GOAL_B` (goal kind x 100000 +
target, 0 for none; kinds SCORE 1, SWEEP 2, WAKE 3, GROW 4, FRIEND 5, and in wave 2 MELT 6 and GATHER 7, whose target
is treat x 1000 + count); `LV_LEFT2`, `LV_LEFT3`; `LV_HOSTS` (friend bits, Pip 1, Coalby 2, Curl 4); `LV_SOOT1` and
`LV_SOOT2` (wave 1), `LV_FROST1` and `LV_FROST2` and `LV_HOLES` (wave 2): 32-bit masks of the left four columns, bit
`y * 4 + x`, mirrored to the right, so every layout is symmetric (a cell in both masks of a pair has two layers);
`LV_SLEEP` (up to 6 fixed cells, 8 bits each, cell + 1; in house 10 of a street the first is the sleeper, the rest
kindlings); `LV_CLUMPS` (wave 3: up to 7 sinking soot cells, 8 bits each, cell + 1, never on a hole, a kindling, the
sleeper or frost). The treat kinds come from the street: `KINDS_EARLY` in streets 1-2, `KINDS_LATE` in 3-4. Consts are
written either way: a const whose initializer names another const folds since the compiler fix bbb177c, and the cart keeps whichever form compiles to fewer ops.

**Street 1 (wave 1; the bot tunes the numbers, 6.3):**

| House | Moves | Goals | Teaches |
|---|---|---|---|
| 1 | 18 | SCORE 2,200 | swapping and the updraft (tip T0, 3.8) |
| 2 | 18 | SCORE 2,800 | Pip eats a match and grows (T1) |
| 3 | 12 | SWEEP 5 of the 6 layers | soot (T2) |
| 4 | 16 | GROW 1 and SCORE 2,600 | Pip's ZIGZAG (T3) |
| 5 | 15 | WAKE 4 (all) and SCORE 2,500 | kindlings (T4) |
| 6 | 14 | SWEEP 8 of the 10 layers | the BELLOWS (T5) |
| 7 | 17 | SCORE 3,500 and WAKE 3 (all) | the POTBELLY (T6) |
| 8 | 17 | SWEEP 10 of the 12 layers and GROW 1 | the SKY LANTERN (T7) |
| 9 | 17 | WAKE 6 (all) and SCORE 3,500 | |
| 10 | 17 | Sleepover: wake Coalby, grow him, fire BIG YAWN, and SCORE 4,800 | befriending (T8) |

**Streets 2 and 3 (wave 2; starting values, which the bot tunes by the procedure below).** Street 2, Kindling Wood:
five kinds, hosts Pip and Coalby, Curl asleep at the Sleepover. Street 3, Chimney Tops: six kinds (TOASTIE joins),
hosts Pip, Coalby and Curl, Puff asleep at the Sleepover. A first play seats the house's `LV_HOSTS`; a replay adds
befriended friends to them in friend order up to three hosts (wave 1 adds every befriended friend, which street 3
would push past the three portraits of 3.4).

| House | Moves | Goals | Hosts | Board | Note |
|---|---|---|---|---|---|
| 11 | 19 | MELT 6 | Pip + Coalby | frost 6 layers | frost (tip T9); tutorial: wins 95%+ |
| 12 | 18 | SWEEP 8 and MELT 4 | Pip + Coalby | soot 8 layers, frost 4 layers | soot and frost together |
| 13 | 15 | SCORE 2,800 | Pip + Coalby | 12 gaps | gaps (tip T10); tutorial: wins 95%+ |
| 14 | 16 | SCORE 4,000 | Pip + Coalby | open | combos (tip T11); tutorial: wins 95%+ |
| 15 | 18 | WAKE 4 and MELT 6 | Pip + Coalby | frost 6 layers, 4 kindlings | kindlings behind frost |
| 16 | 14 | GROW 2 and SWEEP 14 | Pip + Coalby | soot 16 layers | two hosts' tricks; double soot |
| 17 | 24 | MELT 3 and WAKE 2 | Pip + Coalby | frost 4 layers, 8 gaps, 3 kindlings | gaps, frost and kindlings |
| 18 | 22 | SCORE 3,700 | Pip + Coalby | 16 gaps | a heart of 48 cells; breather |
| 19 | 19 | SWEEP 12 and MELT 4 | Pip + Coalby | soot 14 layers, frost 4 layers | the street's hardest board |
| 20 | 14 | FRIEND (befriend the sleeper) and MELT 4 | Pip + Coalby | frost 4 layers, sleeper at (3, 4) | Sleepover: Curl; wins 85%+ |

| House | Moves | Goals | Hosts | Board | Note |
|---|---|---|---|---|---|
| 21 | 19 | SCORE 3,000 | Pip + Coalby + Curl | open | TOASTIE, six kinds (tip T12); tutorial: wins 95%+ |
| 22 | 18 | MELT 6 | Pip + Coalby + Curl | frost 8 layers | thick frost (tip T13); tutorial: wins 95%+ |
| 23 | 19 | SWEEP 8 | Pip + Coalby + Curl | soot 8 layers, 8 gaps | a chimney-shaped board |
| 24 | 19 | GATHER 17 GLASSBEAD | Pip + Coalby + Curl | open | GATHER (tip T14); tutorial: wins 95%+ |
| 25 | 20 | WAKE 4 and MELT 6 | Pip + Coalby + Curl | frost 8 layers, 4 kindlings | kindlings in thick frost |
| 26 | 23 | GATHER 24 TWIG and SWEEP 10 | Pip + Coalby + Curl | soot 14 layers | GATHER Curl's treat |
| 27 | 21 | GROW 3 and SCORE 2,900 | Pip + Coalby + Curl | 10 gaps | three hosts' tricks; a notch; breather |
| 28 | 19 | MELT 6 and WAKE 3 | Pip + Coalby + Curl | frost 8 layers, 4 gaps, 3 kindlings | all the blockers |
| 29 | 23 | SWEEP 14 and GATHER 24 SPARK | Pip + Coalby + Curl | soot 18 layers | double soot, GATHER |
| 30 | 18 | FRIEND (befriend the sleeper) and MELT 10 | Pip + Curl | frost 12 layers, sleeper at (3, 4) | Sleepover: Puff; wins 80%+ |

Each new blocker or goal comes in a tutorial house with a light goal (wins 95%+), then returns in harder company,
with a breather (houses 18 and 27) before each street's last stretch: a sawtooth, not a ramp.

Layouts (verified: every mask mirrors the left four columns, no soot, frost, kindling or sleeper sits on a gap, each
goal's target is at most what the board holds, and a Sleepover's first `LV_SLEEP` byte is its sleeper). Legend:
`.` a plain cell, `s` soot, `S` soot x2, `f` frost, `F` thick frost, `#` a gap (hole), `k` a kindling, `z` the
sleeper. Houses 14, 21 and 24 are open boards.

```
H11        H12        H13        H14        H15     
........   ........   ##....##   ........   ........
........   .s....s.   #......#   ........   ........
........   ..s..s..   ........   ........   ..f..f..
.ff..ff.   ...ff...   ........   ........   .fk..kf.
...ff...   ...ff...   ........   ........   ..f..f..
........   ..s..s..   ........   ........   ........
........   .s....s.   #......#   ........   ...kk...
........   ........   ##....##   ........   ........

H16        H17        H18        H19        H20     
........   ........   #..##..#   ........   ........
.S....S.   ...k....   ........   .S....S.   ........
........   f......f   ........   ..s..s..   ........
..ssss..   ##....##   ........   .f.ff.f.   ..f..f..
..ssss..   ##....##   ........   s......s   ...z....
........   f......f   #......#   ..s..s..   ..f..f..
.S....S.   ...kk...   ##....##   .S....S.   ........
........   ........   ###..###   ........   ........

H21        H22        H23        H24        H25     
........   ........   ##....##   ........   ........
........   ........   ##....##   ........   ........
........   ........   ........   ........   ..F..F..
........   ..F..F..   .s....s.   ........   ..k..k..
........   ..F..F..   ..ssss..   ........   ........
........   ........   .s....s.   ........   .F.kk.F.
........   ........   ........   ........   ........
........   ........   ........   ........   ........

H26        H27        H28        H29        H30     
........   ...##...   #..k...#   .S....S.   ........
.s....s.   ...##...   #......#   ........   ........
.s....s.   ........   .f....f.   ..s..s..   .f....f.
..S..S..   ........   ..F..F..   s.S..S.s   ..F..F..
........   ........   ........   ..s..s..   ...z....
..S..S..   ........   ...kk...   ........   ..F..F..
.s....s.   #......#   .f....f.   .S....S.   .f....f.
........   ##....##   ........   ........   ........
```

The same houses as `LV_` entries 10..29 (entries 0..9 stay as wave 1 shipped them; wave 1's tables are `i64[10]`, so
`warmlings_test.cjs`'s `table()` reads `i64\[\d+\]`):

```
const LV_MOVES: i64[50] = [..., 19, 18, 15, 17, 18, 14, 24, 22, 19, 14, 19, 20, 19, 19, 20, 23, 21, 19, 23, 18, 16, 21, 23, 22, 14, 19, 20, 18, 20, 15, 25, 12, 29, 20, 20, 21, 25, 23, 13, 28];
const LV_GOAL_A: i64[50] = [..., 600006, 200008, 102800, 104000, 300004, 400002, 600003, 103700, 200012, 500001, 103000, 600006, 200008, 705017, 300004, 703024, 400003, 600006, 200014, 500001, 200003, 103000, 705019, 600005, 300004, 200006, 103000, 200007, 300003, 500001, 705021, 300004, 600008, 200005, 103200, 300005, 706022, 400003, 200007, 300004];
const LV_GOAL_B: i64[50] = [..., 0, 600004, 0, 0, 600006, 200014, 300002, 0, 600004, 600004, 0, 0, 0, 0, 600006, 200010, 102900, 300003, 701024, 600010, 102000, 0, 0, 200005, 200002, 102500, 0, 600006, 704017, 200004, 103000, 200004, 400002, 703018, 0, 600005, 200004, 600007, 300003, 705024];
const LV_HOSTS: i64[50] = [..., 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 7, 7, 7, 7, 7, 7, 7, 7, 7, 5, 9, 10, 12, 9, 14, 10, 12, 9, 10, 9, 17, 18, 20, 24, 19, 20, 24, 22, 25, 25];
const LV_SOOT1: i64[50] = [..., 0, 37749792, 0, 0, 0, 34390048, 0, 0, 37815328, 0, 0, 0, 2891776, 0, 0, 37765664, 0, 0, 33838082, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
const LV_SOOT2: i64[50] = [..., 0, 0, 0, 0, 0, 33554464, 0, 0, 33554464, 0, 0, 0, 0, 0, 0, 4210688, 0, 0, 33570818, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0];
const LV_FROST1: i64[50] = [..., 548864, 557056, 0, 0, 271360, 0, 1048832, 0, 40960, 4210688, 0, 278528, 0, 0, 2098176, 0, 0, 33571328, 0, 37765632, 0, 0, 0, 548864, 0, 0, 0, 278528, 0, 0, 0, 0, 278528, 0, 0, 548864, 0, 278528, 0, 0];
const LV_FROST2: i64[50] = [..., 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 278528, 0, 0, 2098176, 0, 0, 16384, 0, 4210688, 0, 0, 0, 0, 0, 0, 0, 278528, 0, 0, 0, 0, 278528, 0, 0, 0, 0, 278528, 0, 0];
const LV_HOLES: i64[50] = [..., 0, 0, 822083603, 0, 0, 0, 208896, 1930428425, 0, 0, 0, 0, 51, 0, 0, 0, 822083720, 17, 0, 0, 0, 0, 3355443200, 0, 0, 3355443200, 0, 285212672, 0, 285212672, 3355443200, 0, 0, 285212672, 0, 3355443200, 51, 822083603, 285212672, 3640655872];
const LV_SLEEP: i64[50] = [..., 0, 0, 0, 0, 892608027, 0, 3486732, 0, 0, 36, 0, 0, 0, 0, 757866011, 0, 0, 2960388, 0, 36, 0, 0, 0, 0, 791289626, 0, 0, 0, 2959138, 36, 0, 791289626, 0, 0, 0, 189635108889, 0, 0, 2959138, 791289626];
const LV_CLUMPS: i64[50] = [..., 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1377540, 3595, 0, 77561726722, 1539, 15440525198338, 0, 3385422155875074, 1539, 117769218, 0, 117769218, 0, 15440525263618, 0, 0, 55935566851, 0, 3666897132585730, 787971];
```

`LV_LEFT2` and `LV_LEFT3` start at the house's moves x 0.38 and x 0.55, rounded, and are then set from the tuning
run (6.3: the goal player's moves left among wins, about its p50 and p85).

**Points a move, for the SCORE goals** (measured: the wave-1 cart patched to 5 or 6 kinds and the hosts named, 24
moves on house 1's open board with a goal it cannot reach, the goal player, 16 seeds; score after N moves, p25 / p50):

| Board | 6 moves | 9 | 12 | 15 | 18 | 21 |
|---|---|---|---|---|---|---|
| 5 kinds, Pip | 1,380 / 1,770 | 2,400 / 2,790 | 2,830 / 3,450 | 3,990 / 4,670 | 4,430 / 5,750 | 5,120 / 6,980 |
| 5 kinds, Pip + Coalby | 1,440 / 1,840 | 2,540 / 3,500 | 3,600 / 5,570 | 4,710 / 6,640 | 5,410 / 11,420 | 6,490 / 13,540 |
| 6 kinds, Pip | 720 / 1,100 | 1,160 / 1,790 | 1,670 / 2,290 | 2,680 / 2,890 | 3,100 / 3,670 | 3,640 / 4,680 |
| 6 kinds, Pip + Coalby | 1,210 / 1,500 | 1,690 / 2,290 | 2,220 / 3,090 | 3,230 / 3,660 | 3,900 / 4,940 | 4,340 / 5,230 |

A sixth kind cuts the points of a move by about a third (fewer lucky cascades), so the street 3 SCORE goals sit
lower than street 2's for the same moves, and a house with gaps scores roughly in proportion to its cells. Each
SCORE target starts below the p25 of its board at its moves; GATHER has no wave-1 counter to measure and starts at
about one popped treat of its kind per move.

**Targets** (`--tune 80`, the policies of 6.3; Glints and the stall check as in street 1):

| Street | Goal player wins | Moves used, won houses (goal player) | Greedy wins | Random wins |
|---|---|---|---|---|
| 2 | 88%+ every house (tutorial houses 95%+, the Sleepover 85%+) | rising from about 55% to about 65% | about 70% falling to about 45% | about 40% falling to about 15% |
| 3 | 85%+ every house (tutorial houses 95%+, the Sleepover 80%+) | rising from about 58% to about 70% | about 60% falling to about 35% | about 30% falling to about 10% |

| 4 | 85%+ every house (tutorial house 95%+, house 40 80%+) | rising from about 60% to about 72% | about 55% falling to about 30% | above 8% |
| 5 | 85%+ houses 41 to 49, 80%+ house 50 | rising to about 75% | at most 30% | above 8% |

The win floor binds; the moves-used share is reported and nudged, since a share much above 65% costs wins (street
1's note in section 11).

**Tuning procedure (wave 2; one pass is one `--tune 80 --houses 11,...,30` run on the built cart):**

1. Build with the starting values. Run `--tune 20` first to catch a house that is far off, then `--tune 80`.
2. For each house below its win floor: add one move, or lower a target by about 10% (SCORE, GATHER) or by one
   (SWEEP, MELT, WAKE); above the floor with a moves-used share well under the street's curve: take one move away.
   Moves first, targets second; never change a layout to tune (layouts are the house's identity).
3. Re-run until every house meets its floor and the shares rise across the street, a breather sitting about 5 points
   below its neighbours.
4. Set `LV_LEFT2` and `LV_LEFT3` from the final run's moves left (p50, p85) and re-run once with `--policies
   goal,greedy,stall` to check that the goal player's 2+ Glint share is at least the greedy and stall players' in
   every house.
5. The first plays: `--tune 80 --first-play` (6.3) plays each tip house from its scripted board, the bot following
   the tip's pointer while a tip shows; the floor there is 95% for the tutorial houses of 3.7.
6. `--campaign 8 --houses 11-30` (one save from house 11 with houses 1 to 10 cleared): Parcels opened near 1 a
   house, Curl and Puff befriended on every seed.
7. Record the table in section 11.

**Street 4, Ember Bridge (wave 3; starting values from the spec, tuned by the same procedure).** Six kinds; Puff hosts
every house; house 40 is the Sleepover that wakes Lulu (`street_friend(39)` is 5). Hole masks (mirrored): ARCH is
`(1 << 27) + (1 << 30) + (1 << 31)`, PARA is `(1 << 24) + (1 << 28)`; frost reuses house 11's rows (548864) and house
22's thick pair (278528). Cells run row by row from the top-left, 0 to 63. The street has no soot layers, so a SWEEP
target is at most the clump count; the tuning run took several houses up to every clump.

| House | Moves | Goal A | Goal B | Hosts | Clump cells | Other layout |
|---|---|---|---|---|---|---|
| 31 | 16 | SWEEP 3 | SCORE 2,000 | Pip, Puff | 3, 4, 20 | T15's scripted board |
| 32 | 21 | SCORE 3,000 | | Coalby, Puff | 10, 13 | |
| 33 | 23 | GATHER GLASSBEAD 19 | | Curl, Puff | none | ARCH |
| 34 | 22 | MELT 5 | SWEEP 5 | Pip, Puff | 1, 6, 9, 14, 17 | frost rows (6 cells) |
| 35 | 14 | WAKE 4 | SWEEP 2 | Coalby, Curl, Puff | 2, 5 | kindlings 25, 30, 41, 46 |
| 36 | 19 | SWEEP 6 | SCORE 2,500 | Coalby, Puff | 1, 3, 4, 6, 10, 13 | ARCH |
| 37 | 20 | SCORE 3,000 | | Curl, Puff | none | a breather |
| 38 | 18 | SWEEP 7 | MELT 6 | Pip, Puff | 1, 2, 3, 4, 5, 6, 11 | PARA, thick frost |
| 39 | 20 | WAKE 3 | GATHER PUFFBALL 17 | Coalby, Puff | 2, 5 | kindlings 33, 38, 44 |
| 40 | 15 | FRIEND (Lulu) | SWEEP 4 | Pip, Puff | 1, 3, 4, 6 | PARA; the sleeper at cell 35 |

The tables are the cart's (`LV_CLUMPS` and the 50-entry `LV_` tables above), tuned by `--tune` (the run is below the
street 5 table). Befriend screen, for every friend: the trick name and a colon (GLOW) at
(20, 86), `trick_text(f)` (MIST) at (20, 94), then `FEED THEM TO GLOW, THEN AGAIN.` at (20, 106); the title shows five
friends at x = 12 + 28 (f - 1).

**Street 5, Hushaby Hill (wave 3; houses 41 to 50).** Lulu hosts every house beside one or two others; there is no new
friend and no Sleepover. `sleepover(h)` is `h % 10 == 9 && h < 40` and `street_friend(h)` is `2 + h / 10`, used at
every site that once tested `h % 10 == 9` or computed the friend inline: the layout, the host check, the results'
befriending, the lane's Zzz marks and the snooze tune. House 50 is the finale: the longest house, every blocker but
frost, no sleeper. When every house is lit the lane stays on house 50.

| House | Moves | Goal A | Goal B | Hosts | Clump cells | Other layout |
|---|---|---|---|---|---|---|
| 41 | 25 | GATHER GLASSBEAD 21 | SCORE 3,000 | Pip, Lulu | none | ARCH |
| 42 | 12 | WAKE 4 | SWEEP 4 | Coalby, Lulu | 1, 3, 4, 6 | kindlings 25, 30, 41, 46 |
| 43 | 29 | MELT 8 | GROW 2 | Curl, Lulu | none | thick frost |
| 44 | 20 | SWEEP 5 | GATHER TWIG 18 | Puff, Lulu | 1, 2, 5, 6, 10, 13 | PARA |
| 45 | 20 | SCORE 3,200 | | Pip, Coalby, Lulu | none | a breather |
| 46 | 21 | WAKE 5 | MELT 5 | Curl, Lulu | none | ARCH, frost rows, kindlings 24, 31, 33, 38, 43 |
| 47 | 25 | GATHER TOASTIE 22 | SWEEP 4 | Puff, Lulu | 2, 3, 4, 5, 12 | holes mask 51 |
| 48 | 23 | GROW 3 | MELT 7 | Coalby, Curl, Lulu | none | thick frost, holes mask 822083603 |
| 49 | 13 | SWEEP 7 | WAKE 3 | Pip, Puff, Lulu | 1, 2, 3, 4, 5, 6, 12 | PARA, kindlings 33, 38, 44 |
| 50 | 28 | WAKE 4 | GATHER GLASSBEAD 24 | Pip, Puff, Lulu | 2, 5, 11 | ARCH and PARA, kindlings 25, 30, 41, 46; no sleeper |

Glints of houses 41 to 45 go in slot 4 bits 20..29 and of houses 46 to 50 in slot 24 bits 21..30.

**Tuning run, houses 31 to 50 (wave 3, `--tune 80` with goal, greedy, stall and random; 2026-12-12).** Win rates of each
policy, the goal player's share of the moves used when it wins, and the goal player's moves left at p50 and p85
(`LV_LEFT2` and `LV_LEFT3`); the last column is the 2+ Glint share of the goal, greedy and stall players. House 31's
first play (`--first-play`) wins 80 of 80.

| House | Moves | Goal | Share | Greedy | Stall | Random | Left p50/p85 | 2+ Glints |
|---|---|---|---|---|---|---|---|---|
| 31 | 16 | 96% | 61% | 70% | 96% | 49% | 6/10 | 58% / 45% / 58% |
| 32 | 21 | 91% | 61% | 69% | 91% | 43% | 8/13 | 55% / 24% / 55% |
| 33 | 23 | 91% | 64% | 76% | 86% | 56% | 8/14 | 55% / 36% / 52% |
| 34 | 22 | 91% | 50% | 66% | 78% | 59% | 11/16 | 56% / 28% / 24% |
| 35 | 14 | 90% | 51% | 55% | 68% | 48% | 7/10 | 65% / 27% / 33% |
| 36 | 19 | 95% | 68% | 49% | 74% | 19% | 5/11 | 64% / 54% / 64% |
| 37 | 20 | 93% | 63% | 55% | 93% | 35% | 7/13 | 58% / 43% / 58% |
| 38 | 18 | 91% | 56% | 60% | 73% | 45% | 8/12 | 60% / 38% / 38% |
| 39 | 20 | 90% | 65% | 74% | 84% | 53% | 7/11 | 56% / 31% / 31% |
| 40 | 15 | 90% | 52% | 68% | 63% | 49% | 8/10 | 53% / 19% / 14% |
| 41 | 25 | 85% | 71% | 66% | 83% | 29% | 7/13 | 54% / 30% / 56% |
| 42 | 12 | 86% | 58% | 50% | 74% | 35% | 6/7 | 49% / 23% / 22% |
| 43 | 29 | 85% | 58% | 55% | 56% | 35% | 14/19 | 53% / 20% / 16% |
| 44 | 20 | 89% | 65% | 71% | 76% | 46% | 7/12 | 52% / 42% / 48% |
| 45 | 20 | 96% | 62% | 69% | 96% | 24% | 8/13 | 51% / 35% / 51% |
| 46 | 21 | 89% | 64% | 46% | 66% | 36% | 8/12 | 51% / 30% / 38% |
| 47 | 25 | 86% | 66% | 68% | 90% | 48% | 7/14 | 59% / 48% / 58% |
| 48 | 23 | 91% | 57% | 53% | 76% | 40% | 11/15 | 51% / 29% / 28% |
| 49 | 13 | 88% | 55% | 48% | 56% | 53% | 6/8 | 63% / 24% / 27% |
| 50 | 28 | 81% | 73% | 70% | 76% | 44% | 8/12 | 51% / 34% / 41% |

Off target, and why: the greedy player stays between 46% and 76% where the plan asks for about 30% on street 5 (the
goal player's edge over it is small once a goal is as plain as a count; moves and thresholds cannot widen it without
taking the goal player under its 85% floor); house 50 wins 81% (the plan's 80% for the finale); houses 41, 42, 43,
47 and 50 sit at 81% to 86% because the floor binds there; house 36's random player wins 19% and house 45's 24%, above the
8% floor. House 31 takes SWEEP 3, every clump, and 16 moves so the goal player's share is about 60%, and house 40 keeps
its FRIEND goal; `LV_CLUMPS` and the layouts are untouched (T15 pins house 31's clumps).


### 3.8 Tutorials (wave 2)

**What street 1 shows a player today, with no word of explanation** (measured on the `41c9a7c` cart: the goal
player, 12 seeds a house; "first at" is the median move at which it first happens):

| House | Happens by itself |
|---|---|
| 1 | a BELLOWS in 10 of 12 plays (first at move 2), a POTBELLY in 8 (move 3), a SKY LANTERN in 5 (move 1), a special fired in 7; Pip grows in 8 (move 2); a trick in 5 (move 5) |
| 2 | a BELLOWS, Pip growing: 12 of 12; a trick in 9 |
| 3 | soot scrubbed in 11 of 12 |
| 5 | kindlings warmed and woken in 12 of 12 |
| 10 | the sleeper wakes in 12 of 12 |

Wave 1 points at a move only in house 1 (its hint) and gives each goal card one line of text. A player meets the
specials and Pip's growth in the first minute, before any of it is explained, so wave 2 teaches in two ways:

- **Scripted tips** T0 to T15 (T15 is wave 3's): a short guided beat on the first play of the house where the thing first matters.
- **Sightings:** the first time GROW, TRICK, BELLOWS, POTBELLY, SKY LANTERN or COMBO happens by luck before its
  scripted tip has run, the cart shows that tip's "what just happened" caption once, at that moment.

**A tip's beat** (all of it pinned):

1. **The board.** A first play of the house while its tip counts unseen (2.6) starts from the tip's scripted board
   instead of a seeded fill: the house layout as usual (soot, frost, gaps, kindlings, sleeper), every other cell's
   treat from `TIP_ROWS`, friends and specials from `TIP_PIECES`, then `g_rng = TIP_SEED`. `fill_board`,
   `seat_friends` and the `find_move` retry loop are skipped (each board is proven to have no standing run and many
   moves). The goals and moves are the house's own; a tip changes no rule.
2. **The pointer.** The cursor starts on the move's first cell. A blinking AMBER corner bracket (2 px arms, 20
   ticks on, 10 off) marks both cells. Nothing is lifted, nothing is dimmed, and every legal move still plays. While
   a pointer shows, the hint (SELECT and the idle wiggle) is the pointer's move.
3. **The caption.** A VOID plate covers the hearth strip at y 123..142 under an AMBER rule at y 122; the tip's
   sprite sits at (4, 127) and two lines of MIST text at (17, 126) and (17, 132). A line is at most 139 px wide
   (35 glyphs, measured with `textw`). The chatter waits until the plate goes.
4. **The event.** Each step but the last waits for an event. When it happens, the step in which it happened finishes
   (the pop or the merge shows), then the board holds for `TIP_LOOK` ticks while a blinking AMBER box marks the area
   (the cell, the column above a BELLOWS, the 3x3, the rows at and below a lantern, the gap's column), then the
   cascade goes on. The previous caption stays up through the look and the cascade; the next caption shows at the
   settle, in the same tick as its brackets (step 5), so a later caption never shows without them. The last caption
   shows at once and stays for step 6.
4a. **Another move on step 0.** Any other matching move leaves the tip on its first step: after the settle the brackets
   come back on the scripted move while that swap makes the same runs through the same swapped cells as on the
   scripted board (`TIP_RUN` holds the first run's marks, cell, kind and length; two specials swapped for T11), and the
   tip ends at once (not marked seen) when it no longer does, so a first-step caption never shows without brackets and
   the brackets never lead to a different match. The test follows the restored brackets after every legal off move of
   T5, T6, T7 and T11 and, for T1 and T9, after known and sampled pairs of off moves.
5. **Later steps** have no scripted move: after each settle the pointer takes the first legal move in `find_move`'s
   order whose run touches the step's focus (the friend, the special, the kindling, the sleeper), else none. The
   search tries at most `MOVE_TRIES` (24) swaps, because one that runs a match scan on every legal swap can pass
   the tick budget after off moves (measured: T6 house 7 at 999,981 units). A try scans only the lines through the
   two swapped cells (`find_matches_at`), and a special's focus walks the cells of the runs it found, so a settle
   with no move for the step costs at most about 515,000 units (T8 house 10 after one off move; T5 and T6 about
   360,000) where the scan of the whole board cost 850,000. A step's caption and the `B: SKIP` label show only while
   a move makes its event, so a step the board cannot take shows neither.
6. **The end.** The last caption stays `TIP_AFTER` idle ticks (the count stops while the board is busy, so a cascade does not use it up) or until the next swap or B; the tip's bit in slot 23 is
   set. A step that waits `TIP_PATIENCE` moves without its event ends the tip quietly and leaves the bit clear, so the
   next first play shows it again; so does leaving the house or losing it mid-tip.
7. **Input is never taken away.** B with nothing lifted ends the tip at once (bit set when its caption was on
   screen; with the caption hidden, B ends the tip for this visit and leaves the bit clear, so a lesson the player
   never saw comes back on the next first play); B with a piece lifted drops
   it, as always, and the tip stays; during a look the cursor still moves and an A waits at most `TIP_LOOK` ticks;
   START pauses and the tip waits. A replay of a house whose tip counts seen has no tip, no pointer and no plate.
8. **Seeing it again:** the pause menu's TIPS book (4.3) pages through every tip that counts seen, and the goal card's
   `SELECT: SHOW ME AGAIN` plays the house once more from the scripted board with its tip (the bit is untouched).
   The goal card shows the tip's last caption and the book its captions after the first, so the caption table is the only tip text in the cart, a direction ("PUSH IT LEFT", "TRY HERE") never shows without its board, and a last caption states its rule on its own, with no "you just did it" opener, since the card shows it before anything was done.

**Sightings** show only when no tip is active, at most one a move and two a house (others wait for a later house),
with no pointer: one look at the event's area and the caption for `TIP_AFTER` idle ticks. The look's box finds the piece where it is when the look starts: a recorded cell is where the event happened, and a new special or a fed friend has risen from it by then, so FORM, GROW and TRICK looks take the nearest piece of the recorded kind. Each has a bit (slot 23) and
counts seen when its tip does.

| Tip | House | Sprite | Captions in order, each waiting for the event after the arrow | Sighting |
|---|---|---|---|---|
| T0 | 1 | SPARK | 0.0 -> MATCH; 0.1 | |
| T1 | 2 | Pip, Tiny | 1.0 -> GROW; 1.1 | GROW shows 1.1 |
| T2 | 3 | soot | 2.0 -> SCRUB; 2.1 | |
| T3 | 4 | Pip, Glowing | 3.0 -> GROW; 3.1 -> TRICK; 3.2 | TRICK shows 3.2 |
| T4 | 5 | kindling | 4.0 -> WARM; 4.1 -> WAKE; 4.2 | |
| T5 | 6 | BELLOWS | 5.0 -> FORM_BELLOWS; 5.1 -> FIRE_BELLOWS; 5.2 | BELLOWS formed shows 5.1 |
| T6 | 7 | POTBELLY | 6.0 -> FORM_POTBELLY; 6.1 -> FIRE_POTBELLY; 6.2 | POTBELLY formed shows 6.1 |
| T7 | 8 | SKY LANTERN | 7.0 -> FORM_LANTERN; 7.1 -> FIRE_LANTERN (matched, blasted or lifting off); 7.2 | SKY LANTERN formed shows 7.1 |
| T8 | 10 | the sleeper | 8.0 -> WARM_SLEEPER; 8.1 -> WAKE_SLEEPER; 8.2 -> TRICK (by the woken friend); 8.3 | |
| T9 | 11 | frost cap | 9.0 -> THAW; 9.1 | |
| T10 | 13 | a DUSK gap square | 10.0 -> MATCH (any match; the bracketed move is the one beside a gap); 10.1 | |
| T11 | 14 | BELLOWS | 11.0 -> COMBO; 11.1 | COMBO shows 11.1 |
| T12 | 21 | TOASTIE | 12.0 -> MATCH; 12.1 | |
| T13 | 22 | frost cap | 13.0 -> THAW; 13.1 | |
| T14 | 24 | the goal's treat | 14.0 -> GATHER (a pop of the goal's kind); 14.1 | |
| T15 | 31 (wave 3) | the clump | 15.0 -> SCRUB; 15.1 | |

House 9 has no tip (it mixes what came before). Event codes (the `T` trace record, 2.4): MATCH 1, GROW 2, TRICK 3,
FORM_BELLOWS 4, FORM_POTBELLY 5, FORM_LANTERN 6, FIRE_BELLOWS 7, FIRE_POTBELLY 8, FIRE_LANTERN 9, SCRUB 10, WARM 11,
WAKE 12, WARM_SLEEPER 13, WAKE_SLEEPER 14, THAW 15, COMBO 16, GATHER 17. The rules set the event's bit and cell in
two globals at each site (one statement each); the tip engine reads them once per resolve step.

**Captions** (caption `t.s` is case `4 t + s` of one `tip_text(id)` switch of `text("line 1\nline 2")` cases; every
line measured with `textw` on both committed modules: the widest is 139 px; both 1.3 greps over them print nothing;
`KING`, `SWEET` and `YETI` checked by eye: none). Rules for new captions: plain present tense, two lines of at most 35
glyphs, ASCII, no callout word of 1.3, a direction ("PUSH IT LEFT") only on the tip's own scripted board, and a tip's last caption
reading on its own.

```
0.0   PRESS A TO LIFT THE TREAT UNDER THE
      CURSOR. PUSH LEFT: THREE ALIKE POP.
0.1   WHEN TREATS POP, THE REST FLOAT UP
      IN THE HEAT; NEW ONES BUBBLE UP.
1.0   PIP EATS ANY MATCH BESIDE HIM.
      MAKE ONE NEXT TO HIM: TRY HERE!
1.1   PIP EATS AND GROWS. FRIENDS GO FROM
      TINY TO PLUMP TO GLOWING.
2.0   SOOT! A POP ON A SMUDGED CELL
      SCRUBS ONE LAYER. POP ONE HERE.
2.1   SOOT SCRUBS OFF ONE LAYER PER POP.
      TREATS FLOAT OVER IT; POP ON TOP.
3.0   PIP IS PLUMP. FEED HIM TWICE MORE
      AND HE FIRES HIS TRICK.
3.1   GLOWING! ONE MORE BITE AND PIP
      FIRES HIS TRICK. FEED HIM AGAIN.
3.2   A GLOWING FRIEND WHO EATS AGAIN
      FIRES A TRICK, THEN SHRINKS BACK.
4.0   A KINDLING NAPS HERE. A MATCH
      BESIDE IT WARMS IT UP.
4.1   ROSY CHEEKS! ONE MORE MATCH
      BESIDE IT AND IT WAKES UP.
4.2   A WOKEN KINDLING HEADS HOME. TREATS
      FLOAT PAST THOSE THAT STAY.
5.0   FOUR ALIKE IN A LINE MAKE A
      BELLOWS. LINE UP FOUR HERE!
5.1   FOUR ALIKE MADE A BELLOWS! MATCH IT
      TO BLOW AWAY ALL ABOVE IT.
5.2   A BELLOWS BLOWS ITS COLUMN CLEAR
      ABOVE IT. MADE LOW, IT CLEARS MORE.
6.0   AN L OR A T OF ONE KIND MAKES A
      POTBELLY. MAKE ONE HERE!
6.1   AN L OR T MADE A POTBELLY! MATCH IT
      AND ITS NEIGHBOURS BECOME ITS KIND.
6.2   A POTBELLY MELTS NEIGHBOURS TO ITS
      KIND. IT SCRUBS SOOT THERE TOO.
7.0   FIVE ALIKE IN A LINE MAKE A SKY
      LANTERN. LINE UP FIVE HERE!
7.1   FIVE ALIKE MADE A SKY LANTERN! IT
      RISES EACH MOVE. MATCH IT ANY TIME.
7.2   A SKY LANTERN LIFTS ITS KIND FROM
      ITS ROW DOWN. THE HIGHER, THE MORE.
8.0   COALBY IS FAST ASLEEP. A MATCH
      BESIDE HIM WARMS HIM UP.
8.1   ROSY! ONE MORE MATCH BESIDE HIM
      AND COALBY WAKES UP.
8.2   HE'S UP! FEED COALBY TO GLOWING,
      THEN ONCE MORE FOR HIS BIG YAWN.
8.3   LIGHT THE HOUSE AND COALBY
      BECOMES YOUR FRIEND.
9.0   FROST! A FROZEN TREAT CAN'T MOVE,
      BUT IT STILL MATCHES. TRY HERE!
9.1   A MATCH THROUGH FROST, OR A BLAST
      ON IT, MELTS IT AWAY.
10.0  THIS HOUSE HAS GAPS: EMPTY SPOTS.
      TREATS FLOAT PAST THEM. TRY HERE!
10.1  TREATS FLOAT PAST A GAP, AND NEW
      ONES HOP OVER IT ON THE WAY UP.
11.0  TWO SPECIALS SIDE BY SIDE? PUSH
      ONE INTO THE OTHER. TRY HERE!
11.1  TWO SPECIALS MAKE A BIG BLAST.
      EVERY PAIR IS IN THE TIPS BOOK.
12.0  A NEW TREAT: THE TOASTIE. SIX KINDS
      NOW, SO LINES TAKE MORE LOOKING.
12.1  MORE KINDS MEAN FEWER LUCKY
      MATCHES. SPECIALS HELP A LOT!
13.0  THICK FROST NEEDS TWO MATCHES.
      MATCH THROUGH IT HERE!
13.1  THICK FROST TAKES TWO MATCHES. HALF
      THAWED, ONLY ITS CORNERS STAY.
14.0  GATHER: POP THE TREAT BY THE GOAL.
      EVERY ONE YOU POP COUNTS.
14.1  SPECIALS GATHER FAST: A SKY LANTERN
      OF THAT KIND LIFTS A LOT AT ONCE.
15.0  A SOOT CLUMP SINKS A ROW EACH MOVE.
      A MATCH BESIDE IT SCRUBS IT.
15.1  SCRUBBED! A CLUMP COUNTS AS SOOT.
      SCRUB ONE ON THE HEARTH: A BUTTON!
```

The book has no titles (review round 7 dropped `tip_title`, 184 ops: a page shows the tip's sprite and its captions after
the first). Thick frost is drawn with a TIDE box inset one pixel inside the cell edge, thin frost keeps only its corner arms, so
the two read apart whatever treat sits under them and the cursor's box, one pixel outside the cell, never matches either. The book's last page ("PUSH ONE SPECIAL INTO ANOTHER") lists each pair and what
its blast does:

```
BELLOWS + BELLOWS: CHIMNEY DRAFT
  BLOWS THREE COLUMNS CLEAR
BELLOWS + POTBELLY: STOKED STOVE
  MELTS A STRIP UP TO THE CEILING
POTBELLY + POTBELLY: STOVE BLOOM
  MELTS A BIG SQUARE, FRIENDS GROW
SKY LANTERN + BELLOWS: FLARE
  BLOWS A COLUMN, LIFTS A KIND
SKY LANTERN + POTBELLY: WARM ROW
  MELTS A ROW, THEN LIFTS ITS KIND
TWO SKY LANTERNS: LANTERN NIGHT
  LIFTS BOTH KINDS, FRIENDS GROW
```

**The scripted boards.** Legend: `1` to `6` a treat (SPARK, COALNUT, TWIG, PUFFBALL, GLASSBEAD, TOASTIE); `a` to `f`
the same treat frozen (frost or thick frost, as the layout says); `p` Tiny Pip, `P` Plump Pip, `c` Tiny Coalby, `u`
Tiny Curl, `f` Tiny Puff; `B` a BELLOWS; `k` a kindling, `z` the sleeper, `o` a soot clump, `#` a gap. Under each board, the move as `cell>cell`
(cell = y x 8 + x): T0 (4, 3) to (3, 3); T1 (3, 4) to (3, 3); T2 (2, 5) to (2, 4); T3 (4, 4) to (4, 3); T4 (1, 5) to (1, 4); T5 (1, 7) to (1, 6); T6 (5, 4) to (4, 4); T7 (2, 7) to (2, 6); T8 (3, 6) to (3, 5); T9 (2, 5) to (2, 4); T10 (1, 4) to (0, 4); T11 (4, 5) to (3, 5); T12 (4, 3) to (3, 3); T13 (1, 2) to (2, 2); T14 (4, 3) to (3, 3).

```
T0 H1      T1 H2      T2 H3      T3 H4      T4 H5   
55123323   32145512   552112p4   41453212   15134411
31425324   22523152   35532243   11332343   24413341
31141141   114p5431   53355345   2354P142   51422144
24434351   31313133   11341132   25534325   2k1p45k2
21352134   52534521   15454354   15243224   51531435
52p32442   43324552   34514142   52524415   153kk313
55115252   15441214   42321335   22153415   51313532
22321415   33515543   33443114   51525221   32135515
28>27      35>27      42>34      36>28      41>33   

T5 H6      T6 H7      T7 H8      T8 H10     T9 H11  
43244524   51225522   25452212   42123233   45p54415
534p3441   p1522533   3p321344   31241235   41452441
25512244   55k15k25   22423133   32352553   15233132
44545411   11434335   54135545   442415p4   2eb53ea2
32125214   51553511   52345443   451z4251   331db251
13543424   354k5455   21242252   31545231   c4212554
34335155   13345125   33533453   21153345   35521123
13144554   21124313   44325515   53221334   52355355
57>49      37>36      58>50      51>43      42>34   

T10 H13    T11 H14    T12 H21    T13 H22    T14 H24 
##53p2##   22144122   35p13625   55115316   25624c31
#434221#   52115324   44241145   63262211   36212113
35322315   23512334   44124533   u4125221   44356215
35414223   45531151   56616144   22d13a53   25535634
43244234   43155145   53115325   36d21e21   42126346
541c5443   244BB4c3   45126645   35363415   53654626
#153454#   33434544   24563u11   44223661   16p2u231
##1431##   45p24134   465c1635   6p55116c   52652515
33>32      44>43      28>27      17>18      28>27
```

T15 (wave 3, house 31; the clumps `o` sit at cells 3, 4 and 20; the move 12>11 makes the one run 9, 10, 11, and the
clump above cell 11 is the only one it touches; found by a search over board seeds, then played through the module with
`g_rng = TIP_SEED`: one chain, one scrub, the other two clumps sink to cells 12 and 28, the house goes on with 15
moves left, 23 legal moves on the first board):

```
T15 H31
526oo566
62252216
4142o425
54113656
33165663
66f66363
63254656
3535p142
12>11
```

T0 to T8 are verified through the module on the `41c9a7c` cart, which has every mechanic they teach: each board
injected after its house's layout with `g_rng = TIP_SEED`, no standing run, the scripted move played as input and
its event seen in the next `S` record, then every later step played to its event by the pointer rule of item 5
(the first legal move in `find_move`'s order whose run touches the friend, kindling or sleeper, or runs through the
special), with the cart's hint when there is no pointer. Moves each later step took, all of them pointer moves: T3
TRICK 1; T4 WAKE 1; T5 FIRE_BELLOWS 1; T6 FIRE_POTBELLY 3; T7 FIRE_LANTERN 1 (matched, long before it could lift
off); T8 WAKE_SLEEPER 1, then Coalby's TRICK 2. So a player who follows the pointer finishes every tip, and
`TIP_PATIENCE` 4 leaves room above the longest step. T9 to T14 need rules that cart does not have (frost, gaps, combos, a sixth kind), so they are checked with JS
copies of the 2.3 rules: no standing run; the move makes exactly the one intended run (through the frozen cell for
T9 and T13) or, for T11, no run at all (it is the combo); hosts Tiny on cells of their kind, away from the move and
its run; at least 12 legal moves. Their seeds are placeholders until the build runs them through the module (6.2
section 13); a board that fails is regenerated with the procedure below and the next seed.

The data, as the cart's consts (`TIP_MOVE` is `a * 64 + b`, the lifted cell and where it goes; `TIP_PIECES` holds up
to four pieces of 13 bits, piece i at bit `13 i`, each `cell + 64 * bd` with Tiny Pip 33, Plump Pip 65, Tiny
Coalby 34, Tiny Curl 35, a BELLOWS of kind k 8 + k; `TIP_ROWS` holds four words a tip, word w carrying cells 16 w to
16 w + 15 at 3 bits each, the cell's treat kind, 0 for a fixed cell or a gap):

```
const TIP_HOUSE: i64[16] = [0, 1, 2, 3, 4, 5, 6, 7, 9, 10, 12, 13, 20, 21, 23, 30];
const TIP_MOVE: i64[16] = [1819, 2267, 2722, 2332, 2657, 3697, 2404, 3762, 3307, 2722, 2144, 2859, 1819, 1106, 1819, 779];
// the first run of the scripted swap: (mark of the lifted cell * 4 + mark of the cell it goes to) * 100000 + its first cell * 1000 + its kind * 10 + its length; 0 when two specials swap
const TIP_RUN: i64[16] = [125043, 126033, 133053, 127033, 132053, 148034, 334053, 148035, 142053, 218023, 216033, 0, 125063, 218043, 125053, 109023];
const TIP_SEED: i64[16] = [1001, 1119, 1213, 1314, 1417, 1501, 1659, 1706, 1830, 1901, 2001, 2101, 2209, 2301, 2401, 3101];
const TIP_PIECES: i64[16] = [2154, 2131, 2118, 4180, 2139, 2123, 2120, 2121, 2142, 18155586, 18180164, 1193119239209707, 150007097410, 150274517200, 153831229573, 19220604];
const TIP_ROWS: i64[64] = [
    151548112516205, 59129388374091, 90324597517002, 182608358363757,
    93137746188371, 119515168789257, 95403507369813, 126252099115305,
    124414121546413, 84219102616285, 88800119606057, 145930568176852,
    124961155267340, 186673947253082, 182816718010537, 45446351698514,
    54645441840745, 73402107864333, 111604350719821, 183439450878669,
    55195120355484, 42165381178218, 151978919679059, 165787242649315,
    121656178300045, 191070372123181, 200459732564813, 111893740574937,
    160068251495210, 196633894368530, 93632609802453, 183433296230235,
    190320930010196, 147990152391379, 49861537120364, 155669440346698,
    55160477207148, 77767535015593, 165625250261083, 199951487898987,
    5673114998592, 115737216001259, 125706806577308, 791348954952,
    151536466970706, 57824965927770, 116922476714588, 154775263037211,
    194169644200555, 159307675911268, 197243901170269, 192506677804386,
    40873572553325, 128312452666467, 182780573685043, 97424055678116,
    110649953568170, 157605614152420, 223525630764116, 183255872386161,
    216786710200725, 236611453977868, 134059728264283, 88626311940766];

```

**Regenerating a board:** start from the house's layout; place the cells that the move completes into the intended
run; fill every other free cell from a pinned per-tip seed with a kind that makes no run, never the run's kind
beside the pattern; seat each host Tiny on a cell of its kind away from the move and its run; reject the board
unless the move makes exactly the intended run (or the combo) and there are at least 12 legal moves; then play it
through the module with `g_rng = TIP_SEED` and keep it only if every later step's focus has a move after the refill.

### Screen tips (wave 3)

Nine more tips, T22..T30, teach the screens and moments that have no scripted board: the Basket (T22, T27), the lane
(T23, T28, T29), the three helpers on the board (T24, T25, T26) and the waiting board's card (T30). Their bits are
22..30 of slot 23. Captions are two lines of at most 35 glyphs in MIST on a VOID plate with an AMBER rule above it,
and a blinking AMBER corner bracket (the wave 2 one: 3 px arms, 20 ticks on, 10 off) shows what the tip is about.

| Tip | Raised | Plate y | Icon | Bracket |
|---|---|---|---|---|
| T22 | lane entry with a helper in the basket; Basket entry | 122 (Basket: 114) | Button | the three helper shelves |
| T23 | lane entry on a night | 122 | candle | the candle count |
| T24, T25, T26 | WARM MILK armed, KETTLE used, HEARTH BREATH armed | 122 | the helper's icon | the cursor cell; the first warmed cell; the cursor cell |
| T27 | a decoration bought; Basket entry with a decoration owned | 122 (Basket: 114) | Button | the picked decoration's owned mark |
| T28 | lane entry with a candle | 122 | candle | none |
| T29 | lane entry on night 2 or later | 122 | candle | the candle count |
| T30 | each card of the waiting board's house | 54 | Button | `A: CARRY ON` |

- **One at a time, raised from state.** `screen_tip_show(t)` does nothing when `TIPS` is 0, the bit is set, or another
  screen tip shows on the same screen. `enter_lane` raises T22, T23, T28, T29 after the night begins, in that order, the
  first unseen one winning; the others come on later entries. A change of screen drops the tip unmarked, so it comes
  back at the next chance.
- **600 ticks** (`SCREEN_TIP_TICKS`) count only while the plate is drawn and the game is not paused; on the board the
  count waits while a wave 2 caption covers the strip and while the card's question is up. At 600 the tip is marked.
- **B** marks the tip when it shows and does nothing else, except on the lane, where it also opens the Wish List, the
  action T23 teaches. The Basket, the card and the board keep their B for the next press.
- **Marking** sets the bit and writes slot 23 at once off the board; on the board the next settle writes it (3.6.1).
- **The plate and the Basket.** The Basket's layout (shelves) puts the picked item's name at y 96, its state line at
  y 108 and the control line at y 134, so the Basket's plates sit at y 114 (19 rows high, rows 115 to 133): all three
  lines stay readable, one above the plate and one below it, and only the empty band between them is covered. The wave 2
  caption plate and the screen tips share `draw_plate(y, height)`.
- **Book.** The TIPS book lists each screen tip once seen, after T15's page: pages 16.. show the tip's text from
  y 30.
- **Wish call timer.** A `WISH DONE!` call does not count down while a screen tip's plate covers the strip, so it is
  not lost under the plate.

---

## 4. Screens and controls

### 4.1 Buttons

A cart sees only the eight buttons (LEFT 0, RIGHT 1, UP 2, DOWN 3, A 4, B 5, START 6, SELECT 7). On phones the page's
touch d-pad and buttons press the same bits, so touch needs no cart code; the cart is designed so one thumb at a time
is enough (no chord is required).

- **Cursor:** a press moves one cell; holding repeats after 14 ticks, then every 4 ticks (prototype). The hold counters count every tick, in every phase, so a direction held through a cascade counts once on the first idle tick, and the cursor may be moved during cascades but never swaps then. The cursor
  wraps at the edges, so any cell is at most 4 presses away in each direction. The idle box is drawn one pixel outside the cell, so a new special's FLAME or AMBER frame on the cell edge stays in view under it.
- **Swap:** A lifts the piece under the cursor (a GLOW frame; the piece bobs up 1 px); a direction then swaps it. A
  again or B drops it. Holding A and pressing a direction does the same in one motion.
- **Hint:** SELECT jumps the cursor to the hinted piece and lifts it, so one press of the shown direction plays the
  hint; after `HINT_IDLE` ticks without input the hinted pair wiggles.
- **Pause:** START: RESUME, HINT, TIPS (wave 2: the tips book of 3.8), HELPERS (wave 3: the panel of 3.6, three rows
  with the count of each helper, a reason line under a row that cannot be used now, B or START back to the list), MUSIC
  (on, off), LEAVE HOUSE (the suspended board, wave 3, keeps the house as it is). START on a busy
  board (a swap, a pop, a rise, a stir or a look) opens the pause at the next idle tick, after the settle's writes;
  on an idle board it opens at once; at the end of a house it does nothing. So every pause item, MUSIC's volume save
  included, runs on an idle board, and nothing is written between a move's swap and its settle (6.4).
- **During a tip** (3.8): B with nothing lifted ends the tip; B with a piece lifted drops the piece, as always, and the
  tip stays; SELECT plays the hint as always, so it jumps to the tip's move when the pointer shows one.

### 4.2 The board screen

| Area | Pixels | Content |
|---|---|---|
| Top bar | y 0..21 | the score (FROST) at (4, 3); goal chips at y 12 (an icon and the count left, up to two) |
| Board | (4, 24) to (99, 119) | 2.2 and 3.2 |
| Side panel | x 104..159 | MOVES label at y 3, the moves left at text scale 2 at y 10 (AMBER; FLAME for the last 5); up to three host portraits (20x20, five heart pips, the trick count) from y 34 (as built: 30 px apart; with three hosts 24 px apart, 3.4); the front Parcel and its warmth bar at y 107..114, replaced by `B: SKIP` in AMBER while a tip shows (3.8); while HEARTH BREATH runs (wave 3), right of the Button count at x 130: the picked kind's treat struck through by a FLAME line and the moves left in MIST |
| Hearth | y 122..143 | CINDER with an EMBER rim and flickering embers (new treats rise out of it); the chatter line at y 133 (`PIP: AGAIN!`, the friend's name in its colour; while a helper pick is armed, `WARM MILK: A PICKS, B STOPS` or `HEARTH BREATH: A PICKS, B STOPS` in AMBER); while a tip shows, the caption box of 3.8 covers the strip and the chatter waits |

The prototype's frames (`renders/bot_sheet.png`) show the board, the callouts, the specials and the friends at this
size; the side panel there is a placeholder.

### 4.3 The other screens

| Screen | Controls | Content |
|---|---|---|
| TITLE | A or START: play | `WARMLINGS` at scale 2 (AMBER, EMBER shadow), the subtitle, your befriended friends bobbing on a mantel, `A: CONTINUE` or `A: NEW HEARTH`; B on a save: START OVER (confirm) |
| LANE | LEFT and RIGHT walk Wick to the next house; A: the goal card; UP: the mantel; DOWN: the album; SELECT: the Basket (wave 3); B: the Wish List (wave 3, from night 1); START: menu | the side-on street: houses 24x28 on a ground line at y 112, 32 px apart, the camera following Wick; windows lit by Glints (`pal`); stars; a top bar with Buttons, from night 1 the candle sprite with `n/7` in AMBER at (60, 3) and (68, 3), and the mantel's three Parcels; the Basket's decorations that are shown, drawn on their houses (3.6); three hint lines at y 118, 126 and 134 (`LEFT RIGHT: WALK  A: GO  START: MENU`, `UP: MANTEL  DOWN: ALBUM`, `B: WISHES  SELECT: BASKET`; before night 1 the last reads `SELECT: BASKET` alone) |
| GOAL CARD | A: light it; B: back; SELECT (wave 2, a house whose tip was seen): show me again | the house name (`NO. 4 COAL CELLAR ROW`), its goals with icons, moves, hosts' portraits, best Glints; wave 2: the last caption of the house's tip in place of wave 1's `draw_tip` text, never step 0, which points at a board that is not there (a house without a tip shows the last caption of the tip for its first goal that has one: SWEEP T2, WAKE T4, GROW T3, MELT T9 in street 2 or T13 in street 3, GATHER T14; SCORE and FRIEND have none, since T8 names Coalby, and such a card shows no caption); a GATHER goal draws its treat beside the count, here and on the board chip, and `SELECT: SHOW ME AGAIN` under it once that tip was seen; wave 3: from y 76 (84 under `SELECT: SHOW ME AGAIN`), at most two lines in AMBER for the night's unfinished wishes that this house helps (`WISH_HELPS`), `PIP: FEED ME 6 TIMES 2/6` |
| WISH LIST (wave 3) | B or A (from `LANE_A_GUARD` ticks in): back to the lane; nothing is written | `WISH LIST` at (62, 4) in AMBER with an EMBER shadow and `NIGHT n` at (118, 4) in STEEL; three rows at y 16, 42 and 68: the speaker's portrait at x 6, `NAME:` in FROST at (30, y+2), `TRY NO. n` in STEEL at (98, y+2) (the first unlit house if it helps, else the first lit one that does; none when done), the wish's text in MIST at (30, y+10), a 90 px bar in SLATE with FLAME progress (GLOW when done) at y+18, the count `n/goal` and the Button icon with `10` in AMBER, or `DONE` in GLOW; then `ALL 3: A CANDLE AND A RIBBON PARCEL` at (6, 96), seven candles at (6, 106), 6 px apart (lit: the candle sprite, unlit: a SLATE block), `7 CANDLES: A STAR PARCEL` at (52, 108), `A PARCEL WAITS FOR A MANTEL SPOT` in FLAME at (6, 120) while one waits, and `B: BACK` in FROST at (6, 134) |
| TIPS BOOK (wave 2, from pause) | LEFT and RIGHT turn pages; B back | one page per tip counted seen (3.8): its sprite and its captions after the first (what happened, never the step that points at a board), no title; a last page lists the six combos with what each blast does (3.3) |
| RESULTS | A: next beat; B: skip animations | 3.6 |
| MANTEL | LEFT and RIGHT pick a Parcel; A taps to open a warm one; B back | the three Parcels with warmth bars; the opening ceremony; an opened Parcel that holds a helper shows its icon at (12, 127) and `+1 <NAME>` in GLOW at (22, 128), with `A: CLOSE` at (120, 128) |
| ALBUM | LEFT and RIGHT turn pages; B back | one page per befriended friend: portrait, hearts, six keepsake frames, the merge slot (0-2 duplicates) |
| BASKET (wave 3) | the d-pad picks along three shelves (no wrap); A buys, or shows or hides an owned decoration, from `LANE_A_GUARD` ticks in; B back; START nothing | Granny Grate (sprite 25 at double size) at the right behind her counter; the three helpers with their counts on the top shelf, the eight decorations as their own small art, four to a shelf, an owned one with a mark (a GLOW sparkle when shown, a STEEL dot when hidden); under the shelves the picked item's name, its price in Buttons (AMBER when affordable) or `SHOWN` or `HIDDEN`, its state line, and `D-PAD: PICK  A: BUY, HIDE or SHOW  B: BACK`; Granny's line (`WHAT CAN I FIND YOU?` on entry, `THERE YOU ARE, DEAR.` after a buy, `SAVE A FEW MORE BUTTONS.` when too dear, `YOU HAVE PLENTY, DEAR.` for a helper at 9) takes the state line's place for one beat (70 ticks) |
| SLEEPOVER card | A | the sleeping friend and `WAKE <NAME>!`; after it, the befriend card with their portrait, trick and voice line |

**Returning to the lane (wave 3).** Every way back to the lane calls `enter_lane()`, the only code that sets the lane
mode: the title's START, the results and the befriend screen, the mantel, the album, the goal card's B and LEAVE HOUSE
(and, with their screens, the Basket and the Wish List). It sets the mode and the screen timer, puts Wick at the
selected house and starts the scene's music; a night that is due begins there (3.6), and a test forces one due on every screen and checks each route. Two routes keep Wick's walk:
the results put him at the house just played, so the walk to the next house shows, and the mantel puts him back where
he stood, so a visit does not skip it. The test finds the lane mode set in one place, and moves Wick away while a house,
the card or the album is up to see that each route brings him back.

---

## 5. Art, sound and code

### 5.1 Sprites (ids pinned at wave 1; at most 56 used)

| Ids | Group | Size |
|---|---|---|
| 0..5 | treats SPARK, COALNUT, TWIG, PUFFBALL, GLASSBEAD, TOASTIE | 10x10 |
| 6..8 | special frames BELLOWS, POTBELLY, SKY LANTERN (drawn over the treat; the lantern tinted by `pal`) | 12x12 |
| 9..26 | friends 1..6 x Tiny, Plump, Glowing (25: Granny Grate Plump, the Basket's shopkeeper in wave 3, a tiny iron stove in a MIST shawl with a FLAME belly window) | 8x8, 10x10, 10x10 |
| 27 | the Sleepover bundle (grey or rosy by `pal`) | 10x10 |
| 28 | kindling (asleep; awake by `pal`) | 8x8 |
| 29, 30 | soot one layer, two layers | 12x12 |
| 31 | frost cap | 12x12 |
| 32 | Parcel (paper, string, ribbon, star by `pal`) | 12x12 |
| 33..44 | keepsake shapes (three tints each and the aglow one by `pal`) | 8x8 |
| 45..49 | icons: Button, heart, Glint, candle, moves | 5x5 to 5x7 |
| 50..53 | lane: house, spare, Wick front A and B | 24x28, 6x20, 7x8 |
| 54 | sinking soot clump | 10x10 |
| 55 | unused (the Basket counter is drawn with rects and the decorations from the cart's art table, not as sprites) | |
| 56 | the MELT goal icon, a frost flake (wave 2) | 5x5 |
| 57..59 | helper icons: WARM MILK (a MIST mug with a FROST steam curl), KETTLE (a STEEL kettle on an EMBER base), HEARTH BREATH (EMBER and FLAME chevrons) | 8x8 |
| 60..63 | free for creators | |

Colours: treats and friends in the fire ramp plus TIDE and MIST; soot SLATE and DUSK; frost MIST, FROST and TIDE;
the lane NIGHT and DUSK with GLOW and AMBER windows. Every sprite block uses the canonical layout (2.1). Literal
budget: about 4,500 bytes of sprite rows. The prototype's five treat sprites and its friend body are the starting
art (`P/proto.tmpl.ember`).

Wave 3's art (every block is authored in the console Sprite panel's canonical layout: `sprite(r"""`, the rows at column 0,
`.` clear, the hex digit of the palette index; the wreath is rects in `DECOR_ART` and takes no id):

- **Lulu** (21, 22, 23): a round TIDE body with a FROST face and dot eyes (VOID), two soft rounded wings behind it with
  an AMBER edge and a GLOW fill (her own warm glow), two 1 px feathery antennae in FROST. Glowing adds SPARK specks on the
  antenna tips and wings. She never has a crescent or moon wing, a night-purple wing, ice-crystal or white-blue wings, six
  wings, a hat, a staff or a fairy companion (1.3).
- **Granny Grate Plump** (25): a STEEL iron stove with a MIST shawl over its top, dot eyes and a small smile on the iron,
  and a FLAME belly window with a BLAZE heart; the flame has no face. She is never scary.
- **Keepsakes** (41, 42): a GLASSBEAD-blue dewdrop with a FROST glint and an AMBER rim light at its foot (the one slot that
  `keepsake_pal` retints), and a wing charm in the AMBER, BLAZE and GLOW slots, so its three tints are amber, TIDE and FOG
  and its aglow one is GLOW (never a pale blue-white wing). No crescent, moon or snowflake; a keepsake has no name on screen.
- **Candle** (48, 5x7): AMBER wax in the 3x5 footprint `draw_candles` leaves SLATE when unlit, a GLOW flame with a SPARK core.
- **Clump** (54): a lumpy SLATE and DUSK ash rock with STEEL flecks; no eyes, no face, no wings, not a round fuzzy ball.
- **Helper icons** (57..59): a MIST mug with a FROST steam curl and a FROST milk top; a STEEL kettle with a handle arc and a
  spout on an EMBER base; two EMBER and FLAME chevrons.

### 5.2 Music and sound (tune blocks written as the Music panel writes them; RC music natives only)

| Tune | Where | Key, mode, lead, tps | Wave |
|---|---|---|---|
| `lamplit` | title, lane | F major, triangle 6, tps 8 | 1 |
| `warmhands` | the board | C pentatonic, pulse 6, tps 10 | 1 |
| `lastcoals` | the last 5 moves (switched at once on the five-moves-left event; the cart never reads `music_pos()`, which `music_kit_test` forbids in a shipped cart) | A minor_pentatonic, square 5, tps 7 | 1 |
| `snooze` | Sleepovers | D dorian, triangle 5, tps 12 | 2 |
| `knitpurl` | the Basket and the album | G mixolydian, pulse 5, tps 9 | 3 |
| `parade` | results, the Parade | A major, square 6, tps 8 | 4 |

Jingles (a step sequencer like LAST EMBER's `tick_seq`, under `music_duck`): a Glint, a heart, a Parcel opening,
an aglow merge, befriending, each friend's four-note motif. Cues: cursor move square 880 Hz 12 ms vol 2; lift pulse
880 Hz 20 ms; swap pulse 660 to 880 Hz 40 ms; no match square 220 to 160 Hz 80 ms; pop triangle at the chain's
pentatonic step; stir noise 300 to 120 Hz 400 ms.

Wave 3 (3.11): `knitpurl` is exactly the block the Music panel's generator wrote (mood upbeat, seed 9, key G, mode
mixolydian, 8 bars, tps 9, lead pulse 5; 647 literal bytes, 9 ops), and `music_scene` plays it for the Basket and the
album (`enter_basket` and the lane's DOWN call `music_scene`; the album's B goes back through `enter_lane`, which
plays `lamplit`). Lulu's four-note motif is `SEQ` entries 46..50, so the table reads 51 entries and a woken Lulu never
reads past it. Cues: the Basket cursor is square 660 Hz 15 ms vol 3; a buy plays the Parcel jingle; a too-dear or
unusable pick plays the no-match cue; a helper spent and a wish done play the heart jingle (a list done is the heart
jingle of its last wish); a Parcel that waited for a mantel spot lands when a Parcel is opened, and that opening's own
jingle plays (the Parcel jingle, or the shiny one for an aglow keepsake).

### 5.3 Code layout (one file, in this order, each section under a `// ----` banner)

Since 2026-12-13 the source is `console/carts/warmlings/main.ember` and 18 parts (plan_RETRO_CONSOLE 4.B.18); the
order below is the order in which `main.ember` imports them, and `console/carts/warmlings.ember` is their bundle.

1. Header comment: the game, the controls, and three remix invitations (recolour a friend in `tint_friend()`,
   redraw a treat, tune a house in the `LV_` tables).
2. Palette, button and sprite-id consts; the pinned test lines (2.4); the tuning block (2.7).
3. House tables (3.7) and wish tables.
4. State globals: board arrays (`bd`, `ly`, `mark`, `rise` as `u8[64]`; runs `u8[32]`), the phase machine, UI,
   progress, prizes; no struct arrays.
5. Sprite functions (5.1), split.
6. Text tables (`friend_name(f)`, `goal_text(g)`, `wish_text(w)`, `house_name(h)`, and in wave 2 `tip_text(id)` and
   `tip_title(t)`, dropped in review round 7) as `switch` statements of `text("...")` calls (a probe measured a `switch` at half the ops of an
   `if` chain); the tip tables of 3.8 sit with the house tables.
7. Board rules (2.3): runs, specials, friends, blockers, rise, cascade, lanterns, the move scan, the stir.
8. Phases: IDLE, SWAP, BACK, POP, RISE, STIR, TRICK, END (one step per tick).
9. Prizes: results, Cuddle Time, Parcels, album, hearts, wishes, streak.
10. Screens: title, lane, goal card, mantel, album, Basket, pause.
11. Drawing: board, panel, hearth, sparks (a 24-slot ring of `u8` arrays), callouts.
12. Saves (2.6).
13. Sound.
14. Lifecycle: `@entry`, `@on_reload` (sprites, the music scene), `@on_tick` (latch input, one update, one draw).

### 5.4 Performance rules (binding; from the measurements in the header and CART2 4.G.7)

1. **The board loop draws plain treats inline** and calls a helper only for friends, specials, pops and fixed cells
   (measured: 15,553 units per idle tick against 21,176 with one call per cell; a call charges the callee's whole
   body every time).
2. **One step per tick:** a swap, a pop, a rise, a stir try, a trick. The move scan runs once per settle (worst
   case a dead board, measured at 139,422 units with everything else of that tick).
3. Small typed arrays only (`u8[64]` costs about 11 units per read); `i64` only for scalars, the house tables (read
   at a house start) and save buffers (read on events). No struct arrays.
4. Rare branches in helpers; dispatch by phase and by screen to small functions.
5. The bot trace helper is called once per settle and returns at once while `BOT_TRACE` is 0.
6. If the ms rows of 2.8 fail, redraw only changed cells on idle ticks (the board needs no `cls` while nothing
   moves) before cutting any feature.

---

## 6. Tests

### 6.1 How the cart is tested before landing

The cart is not in the embedded list until landing (7), so every test feeds the source from
`console/carts/warmlings.ember` to a module through `_ec_src_buffer` and `_ec_load` (as `console_abi_test.cjs`
does), on copies of both committed modules, with node 26 and node 20.

### 6.2 `console/tests/warmlings_test.cjs <module.js> <REPO>` (new in wave 1; wired into ctest and `check_console_web.sh` only by the landing commit)

1. **Compile:** rc 0 and an empty diag text (no warnings); `ec_stat(14)` and `ec_stat(15)` within the wave's 2.8
   budget; a 100,000-byte comment changes neither figure.
2. **The bot** (patched `BOT_TRACE`): plays through the real inputs from the trace (the prototype's `bot.cjs` moved
   into the test). Its own JS copy of the 2.3 rules checks after every settle: no standing run; the hint is a legal
   swap; at least one move exists; a stir only on a board with no move; a swap with no match changes nothing;
   friends never vanish (the count of friend pieces only grows, by wakings); the moves left fall by exactly one per
   matching swap; the goal counts never rise; after a swap with no match the cursor is on the lifted cell. At an `E` it checks the
   Glints against the moves-left thresholds.
3. **Stir:** the patched `DEAD_EVERY` run; every `R` board has no move.
4. **Budgets:** peak units at most 500,000 (gate), with the 250,000 / 40,000 targets reported; ms per tick reported.
5. **Determinism:** two runs with one seed give the same frame hashes every 6,000 ticks and the same score at every
   settle, and play at least 100 settles; the hashes are printed so that `check_console_web.sh` can compare wasm EH with wasm2js.
6. **Saves (6.4).** A Parcel is checked once there: it is on the mantel after a won house.
7. **Hot swap:** in house 3 after its first move (a score above 0 and fewer moves left than the house starts with),
   reloading the identical source returns 1, resets no global (`ec_stat(9)` is 0), the next 40 frames equal those of an
   unswapped run of the same seed and input and so does the next move (score, moves left, board); a changed
   `PTS_POP` hot swaps in place (rc 1, nothing reset) and the next move scores more on the same board.
8. **Originality** (the 1.3 greps over the cart, the guide section and this test file, which builds its pattern from
   halves so a plain grep never finds it, and checks that the pattern matches a fixture of each plural and other form
   it lists) and ASCII.
9. **Music rules:** the static rules of `music_kit_test.cjs` shipped_carts (no `music_pos` token; `music(` only as a statement inside a tune block; every `music_pause(` has a literal 0 or 1, the form that test's traced copy recognises). Its lifecycle comparison runs once the cart is embedded, in `music_kit_test` itself.
10. **Friends and stirs:** friend sizes, specials and fixed cells are unchanged across every stir; a held direction pressed during a cascade moves the cursor once the board is idle.
11. **Prize screens:** the goal bot plays house 1 to its results screen; A during an animated beat finishes it and only
    the next A moves on; on a warm mantel the Parcel reveal ignores A and B until it has played; the hearts beat counts
    from the start of the house.
12. **Pity:** a full album with three warm Parcels and the counter saved at 7; slot 21 never exceeds `PITY` x 262144.
13. **Tips** (wave 2; the only section run with `TIPS` 1): every line of every `tip_text` case is at
    most 139 px by `textw` in a probe cart built from the cart's own switch; for each tip, a new game at
    `START_HOUSE` = its house (that house without Glints) shows the scripted board (the first `S` record's piece rows
    equal `TIP_ROWS` and `TIP_PIECES` over the layout) with the cursor on the move's first cell; a bot that plays the
    pointer's move while a pointer shows sees the `T` records of every step in order and step 99 at the end, and slot
    23 gains the tip's bit; B with nothing lifted ends a tip (step 99, bit set) and B with a piece lifted drops it
    and the tip stays; a replay of the house (Glints > 0) shows no `T` record and its first board is the seeded one;
    no swap waits more than `TIP_LOOK` ticks; a sighting (house 1 with a BELLOWS formed by luck) shows once, sets
    its bit and never shows again; `SHOW ME AGAIN` replays the scripted board and leaves slot 23 as it was; the TIPS
    book's pages are exactly the tips that count seen; while the pointer is followed, a settle with a tip running always
    has a pointer (the settle record carries `g_ptr`, `g_tip`, the step and the caption); after one to three off moves
    no tick passes 900,000 units, and a later step's caption never shows without a pointer; after any other matching move on a tip's first
    step the tip advances, has ended, or shows the scripted move again, and following that move shows the step's event
    (every legal other move for the tips that form a special or combine two, the nearest and the farthest for the rest);
    a save with the migration bit and no tip bit runs the tip of a house with Glints, one without the migration bit does not.
14. **Version-1 save** (6.4): the fixture of 2.6 loads with every field it holds and the tip rules of 2.6.
15. **Houses 11 to 30:** the layout checks of 3.7 (mirrored masks, nothing fixed or frozen on a gap, each goal within
    what the board holds, a Sleepover's sleeper first in `LV_SLEEP`; the test's section 1b reads the tables and checks
    every SWEEP, MELT and WAKE target against the layers and kindlings, every GATHER kind against the street's kinds and
    FRIEND only in a Sleepover), and a start of each house settles with a move and no standing run.
16. **Frost, gaps and combos in the bot's rules copy:** after every settle, gaps hold no piece and keep `ly` bit 4;
    frozen pieces never move and their frost never grows; MELT's count equals the thaw steps seen; GATHER's count
    equals the pops of its kind; a swap of two movable specials always spends a move and is never a no-match swap.
17. **Six kinds and three hosts:** street 3 boards use kinds 1 to 6 (`HOUSE_KINDS` becomes the house's kinds) and seat
    three hosts; no house seats more than three.
18. **Rules probes** (review round 7; the cart's own functions run on boards the test sets up through a probe tick, and
    the marks, pieces and layers are read back): each of the six combos marks or melts exactly its cells (LANTERN NIGHT
    lifts the two lantern kinds and nothing else, and a kindling beside a lifted treat warms one step and stays asleep); TICK IT OFF marks the nearest treat of every kind (two of each with
    the upgrade) and never the friend; SNEEZE clears soot and frost within its reach and nowhere else; a GATHER pop
    counts only the goal's kind; all thirty goal cards show either no caption or one without "HERE" or "PUSH IT"
    (house 18 none, the street-2 Sleepover the thaw caption 9.1, the street-3 Sleepover 13.1, the gather houses
    14.1); a cascade of ten keeps its chain callout, a showing combo plate survives the next link. Section 14 also
    runs a second wave-1 save (ten houses, two friends, a Parcel): it loads with no write, house 11 opens on T9 with
    both friends seated, and only slot 23 and the checksum change.
19. **Plan tables** (the test's section 2b, printed as one `ok plan tables` line): every `const NAME: i64[n] = [...];`
    line of this plan (a line may start with `...` and then holds the tail of the table) equals the cart's table of that
    name in size and values, so a retuned house cannot leave the plan stale.

Wave 2 changes the existing sections as follows (found by reading the `41c9a7c` test): `table()` reads
`i64\[\d+\]`; `WAVE_BUDGET` becomes 19,500 and 14,000; every run but section 13 patches `TIPS` to 0 (the move queue
starts with B, which ends a tip); the goal bot's next-house cap (`Math.min(..., 9)`) and the `h < 10` loop of `--tune` take the
house count from the tables; the rules copy and the swap-with-no-match generator
learn combos, frost and gaps (2.3 rules 1 and 10); the goal policy also weighs frost thawed, pops of a GATHER kind and
combos. The pinned new-game words of 6.4 change in one word: a new game writes slot 23 as 2^21, the migration bit of 2.6.

`warmlings_test.cjs --hashes` runs only 1, the originality part of 8 and the first run of 5. `check_console_web.sh` runs
`--hashes` on both committed modules and compares their hash lines; the ctest entry runs the whole test on a wasm EH build
and `--hashes` on a wasm2js build (the full test takes about 19 minutes on wasm2js under node 20, the version CI runs).

### 6.3 Tuning with the bot

`warmlings_test.cjs --tune N [--houses 3,6] [--policies goal,greedy,stall,random]` plays every house N times
with different seeds (80 for the table in section 11) and prints, per house and policy: wins with a 95% interval,
the share of the house's moves a won house used (mean, 95% interval), Glints 1/2/3 and the share with 2 or more,
the moves left at p50 and p85 among wins. The policies: `goal` (one-move lookahead that weighs the goals still open:
soot under the run, kindlings and sleepers touched, friends fed, specials made, cascade height; it stands for a
player who reads the goal chips), `stall` (the same, but it holds back whatever would finish a goal until 3 moves are
left), `greedy` (the largest immediate match, ties at random, 15% random legal moves) and `random` (a random legal
move). `--tune` also checks that the goal player's share of 2+ Glints is at least the greedy player's in every house
(the check that Glints reward finishing well and not stalling or button-mashing). `--campaign N` plays houses 1 to
12 in a row on one save (`--policies goal` for the goal player) and prints, per run, the Glints, Parcels opened,
keepsakes, Pip's heart points and Buttons.
Targets, street 1: the goal player wins at least 90% of every house and uses a share of the moves that rises across
the street (about 45% at house 1 to about 60% at the Sleepover; how far it can rise is bounded by the win rate, since
the spread of the moves needed is about a quarter of their mean); greedy wins fall from about 95% to about 60% at the
Sleepover and random wins stay above 25%; the goal player's 2+ Glint share is about 55 to 65% and its 3 Glint share
about 20%. Parcels opened per house should be near 1. The table goes into section 11 at each wave.

Wave 2: `--tune` measures replays (`TIPS` 0, seeded boards), which is what a player meets after the first try. The
first play of a tip house starts from its scripted board instead, so `--first-play` (with `--tune N`) plays each tip
house from its scripted board with `TIPS` 1 and the bot's seed varied, the bot playing the pointer's move whenever a
pointer shows and its own policy otherwise (the settle record carries `g_ptr` and `g_tip`, and while a tip runs the bot
queues no leading B, which would end it); the goal player must win at least the house's own floor there (90% for
the street-1 tip houses, as wave 1 tuned their replays; 95% for the tutorial houses of streets 2 and 3). Streets 2 and 3 are tuned
by the procedure and targets of 3.7.

Wave 3 tunes streets 4 and 5 (houses 31 to 50) by the same procedure and the targets of 3.7; the tuned table, 80 seeds
a cell with goal, greedy, stall and random, is in 3.7 under street 5. It was measured at the tuning commit; the `LV_`
tables have not changed since, and a re-run of houses 42, 43 and 50 on the final cart (`--tune 80`, goal and greedy)
gave the same wins, shares of moves and greedy wins (86%, 85% and 81%; 58%, 58% and 73%; 50%, 55% and 70%), with house
42's moves left at p50 and p85 reading 5 and 7 where the table has 6 and 7. As built: the goal player wins 90% to 96%
of street 4 (house 31 96%, house 40 90%) and 85% to 96% of houses 41 to 49, with house 50 at 81% against its 80%;
random stays above the 8% floor everywhere (19% to 59%); house 31's first play from T15's board wins 80 of 80 against
its 95%. Two targets are not met: the goal player's share of moves used does not rise steadily (50% to 68% on street
4, 55% to 73% on street 5; the moves a house takes vary by about a quarter of their mean, so the win floors bound it,
as on street 1), and the greedy player stays between 46% and 76% where street 4 asked for about 55% falling to about
30% and street 5 for at most 30% (3.7 gives the reason). The paired-seed report of the helpers' value (both bots on
the same seeds before and after helpers are bought) and the re-run of the night model of 3.4 on the built bot's counts
were not run for wave 3's landing: the first is report only, and the second needs per-house event counts and house
tables regenerated from the built `LV_` tables, which the repo does not hold (section 11 records both as open).

### 6.4 Saves

- After a pinned start script (clear all 64 slots, cold load, START at tick 30) the 64 words equal the pinned
  new-game words (written at wave 1, like CART2's tick-31 check).
- A JS decoder of 2.6 reads the words after the bot finishes a house: Glints, Buttons, heart points and the mantel
  agree with the trace; slot 63 holds its checksum (slot 53 in wave 3); slots 26..62 are 0.
- Restore: `_ec_reset()` keeps the words; the next `@entry` traces the same houses lit, Buttons, friends and front
  Parcel wrap (the `L` line), and a reload writes no word.
- A one-bit change in slot 5 starts a new game (trace line); a one-bit change above slot 25 changes nothing.
- Wave 2, version-1 saves (2.6): the fixture's 64 words loaded with no input read as the fixture says (7 houses lit
  with Glints `2232122`, 347 Buttons, Pip's 259 heart points and 14 tricks, his album page, matches 212, best chain
  20, Parcel serial 7, salt 11), tips T0 to T6 and the GROW, TRICK, BELLOWS and POTBELLY sightings count seen and
  nothing else does, the lane opens at house 8 with no tip on houses 1 to 7, and a reload writes no word; then house
  8 is played with `TIPS` 1: T7 runs, slot 23 becomes 2^21 + 255 (the migration bit, bits 0 to 6 for the houses with Glints, and bit 7), slots 26 to 62 stay 0 and slot 63 holds the
  checksum. The same fixture with slot 23 = 2^21 - 1 and its checksum fixed shows no tip anywhere.
- Wave 3, wave 2 saves: the fixtures W2A and W2B of 2.6 (checksums 367060613 and 1242096324) load and sit through 40
  title ticks without writing a word, show the lane line `23 229 5 1`, and the first lane entry writes slots 20, 21,
  23 and 63 only (night 1: slot 21 = 1 and 524289; the tip migration: slot 23 = 2113535 and 4194303).
- Wave 3 (the suspended board, slots 26 to 53, not built in waves 1 and 2): leave the house partway, reset, continue: the
  next `S` lines equal the ones before the reset (the board PRNG is saved); a one-bit change in slot 40 drops only the
  suspended board (trace line); slot 53 holds its checksum.
- Wave 3, save discipline: a probe that reads the board's phase after every tick finds no save word
  changed while the board is busy, across every tip played to its end (a tip that ends mid-cascade is written by the
  next idle settle), eight replays of house 1 with their sightings, and MUSIC chosen from a queued pause; START 4 ticks
  into a valid move and into a swap with no match opens the pause on the first idle tick, spending the move in the
  first case and not in the second; START on an idle board pauses at once.

### 6.5 At landing (the commit of 7)

Golden lines for `warmlings` (ticks 600, 1800 and 3600 under a pinned script `warm`, with per-cart gating as in CART2
2.7) are deferred to wave 3. The pinned `warm` script of the landing commit is the 1,301-tick music script (title, lane,
goal card, the board, a pause); it cannot drive a 3,600-tick golden run, and `console_headless_test --write-golden`
writes golden lines for `last_ember`, `hello` and `homefire` only. `golden.txt` therefore does not change at landing,
and the headless test and `console_abi_test.cjs` gain no `warmlings@` golden lookups; the cart's frame hashes are
pinned by `warmlings_test.cjs` section 5 on both modules instead.

---

## 7. Waves and the landing commit

**Wave 0 (done; scratch only):** the prototype and its measurements (header); this plan.

**Wave 1: a complete playable loop.** The cart with: title, the lane (street 1, ten houses including the
Sleepover), the goal card, the board (2.3 rules except frost and holes; five kinds; all three specials; Pip and
Coalby; soot; kindlings; the Sleepover), pause, results (Glints, Cuddle Time, Star of the Night, the Parcel drop),
the mantel and opening Parcels (Buttons and keepsakes for Pip's and Coalby's pages), the album (two pages), hearts and
their thresholds, the main save block, the tunes `lamplit`, `warmhands` and `lastcoals`, and `warmlings_test.cjs`.
Done when: 6.2 green on both modules and both node versions; the 6.3 table for street 1; the wave 1 budgets of 2.8;
1.3 greps clean; frames of every screen looked at; a gallery frame of every friend at every size beside its treat,
looked at at 1x and 3x (Pip and Curl read apart, Coalby shows on the dark board).

**Wave 2: tutorials and the lane fills** (re-split by the wave 2 design: the tutorials joined, and the Basket, the
Wish List and the suspended board moved to wave 3 so the wave fits its size gate). The tutorials of 3.8 (tips,
sightings, the TIPS book, the goal card's replay, the `TIPS` line and the `T` record); streets 2 and 3 (3.7); Curl
and Puff (sprites, tricks, voices, chatter, album pages and keepsakes); TOASTIE and six kinds; frost and thick frost,
gaps, MELT and GATHER; combos; the Sleepover for any friend and three hosts on the panel; `snooze`. Pity and aglow
merges were already built in wave 1. Done when: 6.2 sections 1 to 17 green on both modules and both node versions;
the 6.3 table for streets 2 and 3 and the first-play table; the wave 2 budgets of 2.8; 1.3 greps clean; frames of a
caption over the hearth, a look, the TIPS book, frost and thick frost, a shaped board, every combo and the three-host
panel looked at at 1x and 3x; a gallery frame of Curl and Puff at every size beside their treats.

**Code in the `41c9a7c` cart that assumes street 1** (each must take the house, the street or the friend):
`HOUSES = 10`; the single `street_name()`; `first_unlit()`; the lane's last-house message at `glints[HOUSES - 1]`;
`update_card` setting `g_show_hint = 400` for house 0 only (the tips replace it); `draw_tip(h)` (replaced by the
caption table); `KINDS_EARLY` read everywhere; `apply_layout` placing the sleeper at `h % 10 == 9`; friend 2 (Coalby)
as the only Sleepover friend in `warm_fixed` (`piece(2, 0, 1)`, `friend_bit(2)`), `trick` (`f == 1` zigzag else yawn;
`f == 2` befriends), `begin_results` (`g_friends | 2`), `hosts_for` (`63 - friend_bit(2)`), `keep_friend` (its loop
to 2), `keep_friends`, `no_keepsakes`, `draw_befriend`, `J_COALBY`, `draw_title` (friends 1 to 2), `friend_name`,
`friend_voice` and `draw_chatter` (two friends), the HEARTS beat's `ZIGZAG/YAWN GROWS` line, and `draw_house`'s
`z` mark on house 10; `seat_friends` and the `find_move` retry loop (skipped on a tip board); the panel's 30 px host
pitch (3.4).

**Other tests that run the embedded cart unpatched.** The pinned `warm` script (`WARM_TAPS` in
`console/tests/music_kit_test.cjs`, `warm_script()` in `console/tests/console_headless_test.cpp`) runs WARMLINGS with
`TIPS` 1 on a cleared save. In wave 2 house 1 opens on T0's board with the cursor on (4, 3) and the caption up, so
the script's board taps from tick 400 act on that board. Measured on the wave-1 cart with T0's board injected and
the cursor on (4, 3): the taps still play one move (moves left 18 to 17), as they do on the shipped house 1. Both
tests compare the cart with its own muted and bare copies under the same taps, so they stay valid; the builder
re-checks on the built cart (the caption box and the pointer must not change what the taps do) and, if no move
plays, moves the board taps in both files together (the two lists must stay equal). The pause
taps (START at 550, START at 610) are unaffected: START closes the pause from any item, and TIPS sits after HINT.

**Wave 3: the Basket, wishes and resuming.** The Basket (helpers and decorations, slot 22), the Wish List with
nights and candles, the suspended board (slots 26 to 53), `knitpurl`, and golden lines for the `warm` script (6.5).

**Wave 4: the finale.** Street 4 with sinking soot, Lulu and Granny Grate, Hearth Night, the Long Night Parade,
the kindle streak, the Glow-ups and heart unlocks, `parade`, light and backlight polish, and the guide section
"Remix WARMLINGS" in `docs/guide/40-console/00-ember-pocket.md` (where things live, the save layout, adding a house,
adding a tip).

The landing commit below was made after wave 1 (`41c9a7c` rebuilt both modules with WARMLINGS embedded). Each later
wave ends with the integrator rebuilding both modules in a commit of its own; a wave never commits them.

**The landing commit (one commit of its own, last; made by the integrator, who also rebuilds the modules):**

- `CMakeLists.txt`: append `console/carts/warmlings.ember` to the cart list (index 3).
- `console/tests/console_abi_test.cjs`: `ec_cart_count() == 4`; the names check includes `warmlings` at 3; the
  out-of-range check moves to index 4; the embedded-vs-file loop includes `[3, 'warmlings']`.
- `console/tests/console_headless_test.cpp`: `ec_cart_count() == 4` (line 448), the `i < 3` loop (449), the names vector
  (3753, append `warmlings`), the out-of-range check at 1630 moves from index 3 to index 4 (message too), and the music section gains
  `warm_script()` (6.5: no golden lines yet).
- `console/tests/cart_files_test.cjs` (the id list near line 150): add `warmlings`.
- `tools/page_check/music_check.mjs`: the cart lists near lines 95 and 744 (`GAME_LIST`) gain `warmlings`.
- `docs/guide/40-console/00-ember-pocket.md`: "Three carts ship" becomes four (and the list of names); the recovery
  snippet's id list gains `warmlings`.
- `console/tests/cart_bundle_test.cjs:50`: `names.length === 3` becomes 4. It counts the `.ember` files in
  `console/carts/`, so it is red from the first commit that adds `warmlings.ember` until landing; so is the stale-module
  check of `check_console_web.sh` (`web/console/*.js is stale`), because `console/carts/*.ember` is a build input of the
  committed-module stamp, until the modules are rebuilt and `console/web_module_inputs.txt` is committed with them
  (recorded in section 11; the per-file identity check on `warmlings.ember` is run by hand in every wave).
- `console/tests/music_kit_test.cjs:1467`: `GAME_SCRIPT` gains `warmlings`, the pinned `warm` script of 6.5.
- `tools/check_console_web.sh`: `--hashes` on both committed modules, comparing the frame-hash lines; ctest: the whole
  test on wasm EH, `--hashes` on wasm2js.
- `tools/page_check/files_check.mjs`: `warmlings` joins the two id lists of the shipped section (the pins are computed
  from `console/carts/<id>.ember`, so there is no hand pin).
- `web/console/index.html`: the page description names WARMLINGS beside the other games.
- Already automatic: `ide_sprite_test.cjs` reads every `.ember` in `console/carts/` (the canonical layout gate
  applies from wave 1); the page lists carts from the module (title `WARMLINGS` from the stem).

---

## 8. Risks and mitigations

| # | Risk | Mitigation |
|---|---|---|
| 1 | Friends gather on the top row and stop mattering (the prototype frames show them drifting up) | tricks reach down the board (3.4); hosts start on random cells; matches through the top row still feed them; the 6.3 table reports tricks per host per house |
| 2 | Specials come too often and make it trivial (the prototype's frames show several per move) | the 6.3 tuning raises goals and trims moves first, and changes a 2.3 rule only with the bot table that shows the change; the 6.3 table reports specials made per move |
| 3 | The updraft confuses players used to falling pieces | new treats visibly bubble up from the hearth; the first house's tutorial shows one rise; decision 9.2 keeps falling as a one-const option |
| 4 | wasm2js on node 20 is 3-4x slower (6.2 ms per tick for the prototype) | the ms gates are pinned on node 26, as CART2's were; node 20 recorded; 5.4 rule 6 if a gate fails |
| 5 | A dead-board scan spikes a tick | one stir try per tick (measured peak 139,422) |
| 6 | Originality drift (callouts, special names, end-of-level fireworks) | the 1.3 list and greps at every wave and at landing |
| 7 | A reload rerolls prizes | Parcel rolls from the saved serial and salt (2.5); the wish list from the night counter (2.5) |
| 8 | A broken suspended board costs the main save | separate magic and checksum (measured, 2.6) |
| 9 | Renaming the cart orphans saves | the stem is pinned (2.1) |
| 10 | Sprite slots run out | three sizes per friend are the big cost; tints and states by `pal`; 4 spare plus 4 for creators (5.1) |
| 11 | Timings on a loaded machine | unit counts gate; ms rows re-run once on a quiet machine before failing |
| 12 | Tips nag (wave 2) | one beat per house where a thing first matters; B ends it at once; a replay never shows one; at most two sightings a house; veterans skip the houses they cleared (2.6) |
| 13 | A rule change breaks a scripted board | 6.2 section 13 replays every board through the module on every run; the regeneration procedure of 3.8 rebuilds one in minutes |
| 14 | A tip that cannot finish (the player plays elsewhere) | `TIP_PATIENCE` ends it quietly and leaves it for the next first play; the pointer re-targets after every settle |
| 15 | Frost reads as a lock or a known blocker | rime in the corners only, never across the piece; 1.3 pins its rules; frames looked at at 1x and 3x |
| 16 | The size cap (wave 2 at 19,478 of 19,500 ops; waves 3 and 4 need about 5,000 more) | decision 9.9 before wave 3; the per-function costs of 2.8 show where to trim; captions are a `switch` at about 11 ops each |
| 17 | Six kinds make street 3 too dry | measured: a sixth kind cuts points a move by about a third (3.7); targets start below p25; `--tune` floors per house; decision 9.7 keeps five kinds as the fallback |

---

## 9. Decisions for the user (each has a recommended default; work proceeds on the default unless told otherwise)

1. **Name.** Default: **WARMLINGS** (stem `warmlings`, pinned now). Its nearest neighbour, "Warlings", is a different
   kind of game. Alternative: CINDERPOP. The choice must be made before wave 1's first cart commit; after that the
   stem never changes.
2. **Gravity.** Default: **the updraft** (pieces rise; the specials are built for it). Alternative: classic falling
   (`RISE = 0` in the prototype; the BELLOWS would then blow down and the SKY LANTERN sink). Known neighbour of the updraft: the soda levels of Candy Crush Soda Saga (1.3). Compare
   `renders/compare_sizes.png` (left: updraft, right: falling).
3. **Board size.** Default: **8x8 of 12 px**. Alternative: 7x7 of 14 px (bigger art, fewer cells; the middle frame of
   `renders/compare_sizes.png` uses the same 10x10 art with more air).
4. **Suspended board.** Default: **yes**, saved at a settle once a move is spent (28 slots; about 31,800 units for
   the first write, measured at wave 3). Alternative: a house
   restarts after a reload (frees 28 slots for remixes).
5. **Wick on the lane.** Default: **yes**, HOMEFIRE's Wick lights the houses (a cross-cart cameo, two sprites).
   Alternative: a plain ring cursor.
6. **Keepsake album instead of outfits.** Default: **the album** (outfits for friends sit near a known
   friends-with-outfits game, 1.3). Alternative: cosmetic hats with no effect on tricks (12 sprites).
7. **Six kinds from street 3.** Default: **yes** (TOASTIE joins). Alternative: five kinds throughout (easier).
8. **The idle hint.** Default: **on after 10 s** (`HINT_IDLE = 600`). Alternative: only on SELECT.
9. **The final size cap** (decided 2026-12-12: yes; **raised 2026-12-21**). Waves 3 and 4 together may grow the cart to
   **30,400 ops and 24,000 literal bytes** (it was 28,000 and 24,000). Measured, wave 3 needed about 26,365 ops, with a
   gate of 26,600 ops and 15,000 literal bytes, which left wave 4 1,400 ops and 9,000 bytes (decision 9.17).
   **2026-12-21, user, on the Global Scoreboard overlay (about 2,000 ops) that took the cart to 28,289 ops and 13,881
   literal bytes: "Increase the size budget tbh, seems arbitrary".** The budget is raised, nothing is trimmed: the wave
   3 gate (`WAVE_BUDGET` in `console/tests/warmlings_test.cjs`) is now **29,000 ops and 15,000 literal bytes** (the cart
   with the results fix measures 28,351 and 13,887, so 649 ops and 1,113 bytes of room), and the final cap is
   **30,400 ops and 24,000 literal bytes**, which is that gate plus wave 4's planned 1,400 ops and 9,000 bytes, so wave
   4 keeps its whole plan. Compile time is a risk to watch, not a settled fact. The plan's quiet-machine stand-in (a
   28,088-op cart: about 70 ms on wasm EH and 240 ms on wasm2js, node 26) is the basis for 30,400 ops, and a cart over
   30,000 ops is gated at 130 ms and 450 ms (decision 9.17). Measured 2026-12-21 on node 22.16 (the only node on this
   machine; node 26 is not installed) at machine load 5.8, warm minimum of 5, for the 28,351-op cart: **107 ms on wasm
   EH (over the 100 ms gate of a cart under 30,000 ops) and 269 ms on wasm2js (about 9.5 ms per 1,000 ops, not the 7
   estimated)**. Wave 4 re-measures on a quiet machine with node 26 before it starts, and the gate it must meet
   follows its final op count. Thick frost stays the inset box (option A of the
   wave 2 frost renders).
10. **What wave-1 players see** (wave 2 design). Default: **a tip counts as seen when its house has Glints**, so
    a player who cleared street 1 sees no street-1 tips (they stay readable in the TIPS book). Alternative: everyone
    sees every tip once on the next first play of its house, or on their next visit to it.
11. **TOASTIE** (wave 2 design). Default: **keep the name** as a treat only, with the pins of 1.3 (a character named
    Toasty, or Toastie, is in MultiVersus). Alternative: rename it, for example to TOASTCAP (no game hit when
    searched); the treat's art and kind number do not change.
12. **Sightings and their tips** (wave 2 design). Default: **separate bits**: a lucky BELLOWS in house 1 shows its
    sighting, and house 6's BELLOWS beat still runs (it teaches making one on purpose, and the column blast). Alternative:
    a sighting also marks its tip seen, so the house beat is skipped (fewer interruptions, less teaching).
13. **The goal card's replay** (wave 2 design). Default: **yes**, `SELECT: SHOW ME AGAIN` replays a house's tip from
    its scripted board (one more play of the house). Alternative: the TIPS book only.
14. **`snooze` in wave 2** (wave 2 design). Default: **yes**, the Sleepovers of houses 20 and 30 get their tune with
    them (a tune block costs literal bytes, not ops). Alternative: move it to wave 3 with `knitpurl`.
15. **Chimney Tops** (wave 2 design). Default: **keep it** as the name of street 3 (a real trail and a phrase in a
    well-known song, no game; 1.3). Alternative: CHIMNEY ROW.
16. **The suspended board in wave 3** (wave 2 design). Default: **yes**, it moves from wave 2 to wave 3 with the
    Basket and the Wish List, so wave 2 fits its size gate; until then leaving a house restarts it, as in wave 1.
    Alternative: keep it in wave 2 (about +600 ops by the wave-1 cost of `load_all` and `save_all`, past the 19,500
    gate unless something else moves).
17. **The cap split** (wave 3 design). Default: wave 3 gate 26,600 ops and 15,000 literal bytes (29,000 ops since 2026-12-21, decision 9.9); wave 4 1,400 ops and
    9,000 literal bytes. Wave 4 keeps Granny as a friend with her wishes, Hearth Night and its tips, and gives up the
    Long Night Parade, the kindle streak, the Glow-ups and heart unlocks and the light polish unless its measured
    prototype has room. Alternatives: ask for a 29,000-op cap, which is still under 30,000 ops, where the 100 ms and
    350 ms load gates apply (carts over 30,000 ops get 130 ms and 450 ms); or cut wave 3's card wish lines, door blink,
    HEARTH BREATH indicator and book pages (-272 ops, measured) and give wave 4 about 1,670.
18. **The Wish List's layout** (wave 3 design). Default: **A, rows** with the speaker's portrait, the wish, a progress
    bar and `TRY NO.`, built. Alternatives: B, a letter card with a check box a wish; C, speech bubbles with progress
    pips (rendered with the same lines; at most 20 ops more than A; the width and Wish List tests would follow).
19. **Candles on the lane** (wave 3 design). Default: **B, one candle and `n/7`** in the top bar, built. Alternative: A,
    seven candles in a row (20 ops cheaper; the bracket of T23 and T29 widens from 28 to about 46 px).
20. **Decoration spots** (wave 3 design). Default: **the wreath on the door top** (8x8, B) **and the flower box under
    the right window** (C), built. Alternatives: round 1's spots (A) or the other letter of each; no op changes.
21. **Where a lane screen tip's plate sits** (found while looking at the wave 3 frames). Default: **as built, y 122**,
    which cuts through the first hint line (`LEFT RIGHT: WALK`); the Basket's and the card's plates are clear.
    Alternative: y 118, 25 px high, covering all three hint lines (two constants and a few ops; no frame hash moves,
    since the hash run has tips off).

---

## 10. Deferred

- A "dirty cell" renderer (5.4 rule 6), unless a ms gate needs it.
- More streets, a level editor in the cart, anything daily (there is no clock).
- Sharing a Hearth Night score (no network).
- Tips for the mechanics of waves 3 and 4 (the Basket, wishes, sinking soot, Hearth Night): each wave adds its tips
  to the tables of 3.8 when its mechanic lands (slot 23 has bits 22 to 30 free).
- Buttons have nothing to buy until the wave-2 Basket; the counter stays on the mantel, the results and (for the house in play) under MOVES on the board, and every Parcel opening moves the album (a keepsake or a bonus pip).

## 11. Results

### Wave 1 (as built, after review round 3)

- Compiled size 15,644 ops and 6,267 literal bytes (gates 16,000 and 16,000, so 356 ops of room; HOMEFIRE is 32,626
  and 19,488). Units per tick under the bot (the round-3 cart; the final cart is in round 5): peak 93,293, mean 32,214 (the same on every module and node), against
  the gates of 2.8.
- Frame hashes at ticks 6,000 and 12,000: `1efb21b7`, `f6172e8` on wasm EH and wasm2js, node 26 and node 20;
  `check_console_web.sh` compares the two modules' lines.
- ms per tick under the bot (`warmlings_test.cjs` section 5, 12,000 ticks of house 7), each module run serially, one
  node after the other, on a machine other jobs shared (load average 1/5/15 minutes before the run), so every figure is
  an upper bound. Wall time is the whole test.

| Node | Module | ms per tick, mean | worst | Wall time | Load before |
|---|---|---|---|---|---|
| v26.5.0 | wasm EH | 0.59 | 9.8 | 70 s | 8.22/10.81/11.38 |
| v26.5.0 | wasm2js | 2.34 | 143.7 | 259 s | 11.55/11.48/11.60 |
| v20.18.1 | wasm EH | 0.67 | 10.8 | 79 s | 11.67/12.72/12.18 |
| v20.18.1 | wasm2js | 9.36 | 638.9 | 1,142 s (load 30/18/15 after) | 9.38/11.69/11.83 |

  The node 20 wasm2js run is the one CI uses and takes 19 minutes, which is why `check_console_web.sh` and ctest give
  the wasm2js module only `--hashes` (section 6.2). The node 26 wasm2js worst tick of 143.7 ms was one tick of 12,000 on a loaded machine; the re-runs of round 4
  are in the next subsection and meet the 100 ms of 2.8.
- Native: `console_headless_test` 1,669 checks, 0 failed, `golden: matches` (the cart is not in the golden file, 6.5).
- Not built in wave 1: a suspended board (leaving a house restarts it), friends other than Pip and Coalby, streets
  other than street 1.
- 1.3 greps (the whole-word patterns of the gate over the cart, the guide and the test file) are clean at this commit;
  the words KING, SWEET and YETI were checked by eye: none.
- 6.3 table, street 1, 80 seeds per cell (`warmlings_test.cjs --tune 80`; houses 4 and 8 from the run after their
  retune). Wins with 95% intervals. Used: the share of the house's moves a won house used by the goal player (mean,
  95% interval). 2+ Glints: the share of wins with 2 or 3 Glints (goal / greedy / stall player). Left: the goal
  player's moves left among wins, p50 / p85, which `LV_LEFT2` and `LV_LEFT3` follow.

| House | Goal wins | Used | Greedy wins | Stall wins | Random wins | 2+ Glints | Left |
|---|---|---|---|---|---|---|---|
| 1 | 100% (95-100) | 42% +-4 | 96% (90-99) | 100% (95-100) | 85% (76-91) | 56% / 35% / 56% | 10 / 14 |
| 2 | 99% (93-100) | 50% +-4 | 89% (80-94) | 99% (93-100) | 59% (48-69) | 57% / 42% / 57% | 9 / 13 |
| 3 | 95% (88-98) | 46% +-4 | 79% (69-86) | 86% (77-92) | 61% (50-71) | 54% / 25% / 23% | 7 / 9 |
| 4 | 98% (91-99) | 51% +-5 | 73% (62-81) | 96% (90-99) | 46% (36-57) | 55% / 26% / 52% | 8 / 11 |
| 5 | 95% (88-98) | 52% +-4 | 75% (65-83) | 94% (86-97) | 69% (58-78) | 58% / 35% / 36% | 7 / 11 |
| 6 | 98% (91-99) | 49% +-4 | 61% (50-71) | 83% (73-89) | 45% (35-56) | 68% / 41% / 24% | 7 / 10 |
| 7 | 93% (85-97) | 57% +-5 | 75% (65-83) | 90% (81-95) | 48% (37-58) | 53% / 20% / 42% | 8 / 11 |
| 8 | 99% (93-100) | 53% +-4 | 59% (48-69) | 98% (91-99) | 40% (30-51) | 62% / 40% / 28% | 8 / 11 |
| 9 | 91% (83-96) | 57% +-4 | 71% (61-80) | 93% (85-97) | 45% (35-56) | 64% / 39% / 41% | 7 / 10 |
| 10 | 91% (83-96) | 60% +-5 | 59% (48-69) | 78% (67-85) | 26% (18-37) | 56% / 28% / 48% | 7 / 11 |

  The review asked for a rise to about 80 percent of the moves used at houses 9 and 10. It is not met: the goal
  player's share rises from 42 percent at house 1 to 60 percent at the Sleepover, while it wins 91 to 100 percent of
  every house. The moves a house takes vary by about a quarter of their mean, so a share near 80 would cost the goal
  player a quarter of its wins; the houses are tuned for 90 percent or more wins instead. Greedy wins fall from 96 to
  59 percent (the Sleepover), with houses 4 and 8 at 73 and 59 percent; random wins fall from 85 to 26 percent. The
  stalling player no longer gains: its 2+ Glint share is at or below the goal player's in every house (checked by
  `--tune`).
- Campaigns (`--campaign 20 --policies goal`, houses 1 to 12 in a row on one save): 9 to 11 Parcels opened per 12
  houses, 3 to 6 keepsakes, Pip at 415 to 619 heart points (5 hearts at 600), 367 to 556 Buttons (round 5 re-tuned the hearts: next subsection).
- Red gates: `cart_bundle_test` (it counts the shipped carts) from the first cart commit (0f69ddf) until the landing
  commit, which updates its count. The stale-module check of `check_console_web.sh` (`web/console/*.js is stale`: the
  cart is a build input of the committed modules) from the first cart commit, and `console_abi_test` (cart count and
  names, stale embed) and `cart_files_test` (warmlings is not embedded) from the landing commit, all until the modules
  are rebuilt and `console/web_module_inputs.txt` is committed with them.
- The warmlings part of `check_console_web.sh` on node 20: 79 s for the full test on wasm EH and 87 s for `--hashes` on
  wasm2js (about 170 s, load about 11); round 4 timed the whole script (next subsection).

### Review round 4

Changes: a replay of the Sleepover seats Pip only, so the sleeper's wake brings Coalby in as on the first play; the goal
card shows the Glint lines (round 5 reworded them to `MOVES 18  2 GLINTS AT 10, 3 AT 14`); A is ignored for the first 20 ticks of the lane, 30 of the
goal card and 15 of every results beat; a keepsake roll on a shiny one walks on to an unowned keepsake, then to one that
is not shiny; the Star of the Night goes only to a house with more than one host; three text slips (house 3 and 7 tips,
the lane's z mark); named globals and keepsake states. The originality gate lists plurals and other forms and checks
that it matches a fixture of each; the hot swap test swaps after the first move and checks the next move; `--tune` and
`--campaign` exit 1 on a failed check, and `--tune` checks the Glint shares only from 80 seeds (at 20 the shares of the
goal and greedy players differ by sampling noise: houses 3 and 9 failed by 5 and 3 points). SNUGGLE left the plan (1.3,
3.6).

- Compiled size 15,841 ops and 6,277 literal bytes. Frame hashes at ticks 6,000 and 12,000: `51aa7baf`, `25d4f934` on
  wasm EH and wasm2js, node 26 and node 20.
- `--tune 80 --policies goal,greedy`: the Glint check passes in all ten houses; the win and Glint figures of the table
  above are unchanged (no rule of play moved). Native `console_headless_test`: 1,669 checks, 0 failed, `golden: matches`.
- Compile time of the final cart, warm minimum of 5, cold / identical hot swap, on a machine at load 13/26/25 (an upper
  bound): node 26 wasm EH 50.2 / 46.0 ms (budget 100); node 26 wasm2js 154.2 / 135.9 (budget 350); node 20 wasm EH
  100.6 / 95.1; node 20 wasm2js 286.0 / 184.3 (node 20 for information).
- Worst tick (full test, 12,000 ticks of house 7): node 26 wasm2js mean 1.73 ms, worst 12.1 ms (load 9.4); node 20 wasm EH
  mean 0.71, worst 17.1 (load 12.6). The 100 ms budget of 2.8 is met; the 143.7 ms above was scheduling noise (its units
  were a third of the peak).
- `check_console_web.sh` on node 20, run alone as far as the machine allows (load 19/20/15 before, 13/26/25 after), on this
  branch with the committed three-cart modules: 696 s in total, of which `warmlings_test` 134 s (`--hashes` on both
  modules, down from about 200 s for the full test on wasm EH plus `--hashes`), so 562 s without it; music_kit_test
  129 s, audio_test 31 s, cart_bundle_test 6 s. It ran to the end past its expected red gates (`cart_files_test`,
  `console_abi_test`, the stale embed and stamp). `plan_MUSIC_KIT` pins the script at 6 minutes on this Mac so that a CI
  runner at half the speed stays inside the 15-minute job: the script was already over that pin at 562 s without
  WARMLINGS on a loaded machine, and with it is at 696 s; the user decides whether the pin or the job limit moves.

### Review round 5

Changes: `HEART_AT` is `[10, 50, 120, 240, 400]` (the Star of the Night went to houses with more than one host in round 4,
so houses 1 to 9 gave a one-host house 20 fewer heart points and Pip's third and fourth hearts came two to four houses
later; the plan's "5 hearts around the end of a campaign" was false at 600); the HEARTS beat draws a bar toward the next
heart, so every house shows progress; Coalby has two AMBER eyes in all three sizes (his Tiny form read as a smaller coal
treat on the board; the other options, a FOG body and a FLAME tuft, were rendered and are not used); the merged keepsake
is AGLOW, not the Pokemon series' word (1.3); the goal card's Glint line reads `MOVES 18  2 GLINTS AT 10, 3 AT 14`; the
lane's sleeper mark is a 5x5 z; STOVE BLOOM replaced BIG BAKE, and 2.3 and 3.5 say a woken kindling leaves its cell in a
puff of sparks; 1.3 gained the Calcifer, bubble bear and win-streak neighbours. The originality gate now also lists the
neighbour names of 1.3 and the self-check has a fixture for each plural form; the section prints its ok line only
when nothing failed. The pinned `warm` music script presses A at tick 95, not 90, because the goal card takes A only
after 30 ticks (it opens at tick 60); at 90 the script never played a move.

- Compiled size 15,902 ops and 6,289 literal bytes (98 ops of room under 16,000). Frame hashes at ticks 6,000 and 12,000:
  `51aa7baf`, `c9eeea4c` on wasm EH and wasm2js, node 26 and node 20.
- Units per tick under the bot, final cart: peak 93,293, mean 29,650 (every module and node). Node 26 wasm EH ms per
  tick mean 0.39, worst 6.9; node 20 wasm EH mean 1.04, worst 38.0 (a machine at load 12 to 19 with other jobs running;
  the budget of 2.8 is met).
- Campaigns (`--campaign 8 --policies goal`, houses 1 to 12 on one save): 9 to 11 Parcels opened, 4 to 6 keepsakes, Pip
  at 371 to 489 heart points (5 hearts at 400 in 5 of 8 seeds), 415 to 544 Buttons.
- Native `console_headless_test`: 1,669 checks, 0 failed.
- `--tune 80 --policies goal,greedy`: the Glint check passes (no rule of play moved).

### Wave 2 (as built)

Tutorials (tips T0 to T14, sightings, the TIPS book, slot 23), street 2 (frost, gaps, combos, Curl, the THAW goal) and
street 3 (the sixth treat, the GATHER goal, Puff), thirty houses in all.

- Compiled size 19,478 ops and 10,180 literal bytes, inside the gate of 19,500 and 14,000 (review round 7 moved the
  test channel out of the shipped cart; round 8 shared the draw helpers; round 9 turned the goal-to-tip chain of
  `card_caption` into the `GOAL_TIP` table, dropped `focus_hit`'s warm-only mode, which no step ever needed, and spent
  the ops on the bracket check and the look box of a match; round 10 added a net 15: the capped pointer search, the migration of
  2.6 and the hidden caption, less the signature check, the shared cursor step and the hint box). Compile time (round 8), warm minimum of 5, node 26 wasm
  EH: 43.6 ms at a machine load of about 15 (budget 100).
- Units per tick under the bot (round 12 run, the same on both node versions): mean 34,094, peak 201,652, under the gate of 500,000 (targets 250,000 and 40,000; the
  mean is a little over its target, which the section 2.8 gate does not bind). Machine load 3 to 19 during the run.
- Native `console_headless_test` (Homebrew llvm, load 6 to 12): 2,424 checks, 0 failed. Full `warmlings_test` passes
  on wasm EH under node 26 (3 min) and node 20 (5 min); `--hashes` passes on wasm2js under node 20; `--tips` passes
  under both. The ctest limit of `console_warmlings` and `console_headless` is 1,500 s.
- Frame hashes at ticks 6,000 and 12,000 (tutorials off): `311fc79e`, `20bc27`, equal on wasm EH and wasm2js, node 26
  and node 20. They were `cdb96eee`, `a18a2b91` until review round 9 retuned houses 11, 18, 24, 26 and 27, then
  `66bfa8be`, `c8449cf3` until round 10 retuned houses 13, 14, 16, 19, 20, 22 and 30, which the hash run's bot plays
  through; the cart's code alone, on the old tables, still gives the old pair.
- Review round 9 (the third pass of the second verify): a restored bracket pointed at a plain match after an off move
  (T6, T7, T11), the scripted board of T6 left its second step without a pointer, house 24 and the Glint check of
  house 21 missed, `--first-play` skipped the tip, LANTERN NIGHT woke a kindling, and the wording nits. The rest of
  the section is the result of the one full pass that followed.
- Review round 10 (the verify of round 9): the pointer search of a later step could pass the 1,000,000-unit tick
  budget after off moves (T6 house 7 trapped at 999,981) and is capped at `MOVE_TRIES`; a restored bracket could point at
  a plain match after two off moves and now needs the scripted swap's runs through its cells (`TIP_RUN`); a later
  step's caption and `B: SKIP` hide while no move makes the event; a tip that ended quietly runs again after its house
  gets Glints (the migration bit of 2.6); the idle cursor is drawn outside the cell, clear of a new special's frame;
  the house 1 goal card states its rule; houses 13, 14, 16, 19, 20, 22 and 30 lost moves; `TIP_SEED` of T2, T4 and T8
  changed; and the plan's const tables are now checked against the cart by the test.
- Review round 11 (the verify of round 10): a later step's caption showed for about 0.5 s in the cascade of an off
  move and then hid (caption and `B: SKIP` now show at the settle with the brackets, and the previous caption stays up
  through the cascade; a test traces every frame); B with the caption hidden marked the tip seen (it no longer does);
  caption 1 names the heat again; the pointer search cost up to 850,000 units a settle (a try scans the swapped
  lines, a special's focus walks the runs: 515,000 at most; the bound in the tips test is 550,000, and `run_at`,
  `makes_run_back`, the lantern's blast, the manhattan distance and `start_house` were shortened to make room: 19,477
  ops); houses 14 and 22 gained a move; the Glint thresholds of eight houses follow p50 and p85; `TIP_SEED` of T1 is
  1119; the plan's T10 row says the bracketed move is the one beside a gap (a match that touches no gap column also
  advances the tip: 12 of 19 off moves in house 13; a column check needed about 30 ops the wave did not have). The
  frame hash at tick 12,000 is `5af7ebae`.
- Review round 12 (the verify of round 11): house 11, the frost tutorial, won 91% on bases tuning never used, and
  houses 21 and 26 were just under their floors there, so houses 11 and 21 have 19 moves and house 26 23, with
  `LV_LEFT2` and `LV_LEFT3` of the three at the goal player's p50 and p85 over the three bases (the seed bases
  paragraph below has the figures); every tutorial house is now at 95% or more on both independent bases. The captions
  say the lantern lifts a kind, no longer call a house "whole" and name the treat under the cursor; two names changed
  in the cart (`sight_event`, `COALBY_TIP`). Frame hashes `311fc79e` and `20bc27`: the hash run's bot plays the three
  houses.

6.3 table, houses 11 to 30, `--tune 80 --policies goal,greedy,stall` on the final tables (wins with a 95% interval,
the share of its moves the goal player used among won houses, 2+ Glints, moves left of the goal player's wins). Rows
18 and 27 come from a run of those two houses after their last change (house 18 two moves and a score of 3,700,
house 27 one move) and rows 13, 14, 16, 19, 20, 22 and 30 from the round-10 run after theirs (80 seeds, goal, greedy
and stall; the random player won 53%, 26%, 19%, 35%, 53%, 56% and 58% of them), the rest from one run over houses 11 to
30; no house reads another's numbers. The Glint check (goal player's
2+ share at least the greedy player's) passes in every house, and the goal player's share is never under the stall
player's.

| House | Moves | Goal | Greedy | Stall | Used | 2+ Glints (goal / greedy / stall) | Left p50 / p85 | `LV_LEFT2` / `LV_LEFT3` |
|---|---|---|---|---|---|---|---|---|
| 11 | 19 | 96% (90-99) | 75% (65-83) | 81% (71-88) | 49% +-5 | 49% / 32% / 40% | 9 / 15 | 10 / 13 |
| 12 | 18 | 90% (81-95) | 61% (50-71) | 78% (67-85) | 61% +-5 | 57% / 47% / 39% | 7 / 11 | 7 / 11 |
| 13 | 15 | 95% (88-98) | 83% (73-89) | 95% (88-98) | 61% +-5 | 51% / 48% / 51% | 6 / 9 | 6 / 9 |
| 14 | 17 | 98% (91-99) | 86% (77-92) | 98% (91-99) | 54% +-5 | 55% / 43% / 55% | 8 / 11 | 8 / 12 |
| 15 | 18 | 90% (81-95) | 66% (55-76) | 81% (71-88) | 56% +-5 | 57% / 40% / 35% | 8 / 12 | 8 / 12 |
| 16 | 14 | 96% (90-99) | 65% (54-75) | 76% (66-84) | 62% +-4 | 53% / 46% / 10% | 6 / 8 | 6 / 8 |
| 17 | 24 | 89% (80-94) | 71% (61-80) | 78% (67-85) | 47% +-5 | 55% / 42% / 44% | 13 / 18 | 13 / 18 |
| 18 | 22 | 99% (93-100) | 75% (65-83) | 99% (93-100) | 54% +-4 | 54% / 45% / 54% | 10 / 14 | 10 / 14 |
| 19 | 19 | 95% (88-98) | 74% (63-82) | 84% (74-90) | 58% +-4 | 58% / 41% / 33% | 8 / 12 | 8 / 12 |
| 20 | 14 | 93% (85-97) | 64% (53-73) | 65% (54-75) | 59% +-5 | 58% / 43% / 35% | 6 / 9 | 6 / 9 |
| 21 | 19 | 98% (91-99) | 65% (54-75) | 98% (91-99) | 62% +-4 | 54% / 48% / 54% | 7 / 11 | 7 / 12 |
| 22 | 20 | 98% (91-99) | 68% (57-77) | 96% (90-99) | 48% +-4 | 54% / 37% / 35% | 11 / 15 | 11 / 15 |
| 23 | 19 | 86% (77-92) | 56% (45-67) | 71% (61-80) | 54% +-5 | 51% / 20% / 28% | 10 / 13 | 10 / 13 |
| 24 | 19 | 96% (90-99) | 84% (74-90) | 94% (86-97) | 56% +-5 | 53% / 31% / 44% | 9 / 12 | 9 / 12 |
| 25 | 20 | 95% (88-98) | 63% (52-72) | 81% (71-88) | 55% +-4 | 61% / 34% / 29% | 9 / 13 | 9 / 13 |
| 26 | 23 | 94% (86-97) | 66% (55-76) | 95% (88-98) | 69% +-4 | 51% / 30% / 39% | 8 / 11 | 8 / 12 |
| 27 | 21 | 93% (85-97) | 54% (43-64) | 74% (63-82) | 68% +-4 | 51% / 35% / 36% | 7 / 11 | 7 / 11 |
| 28 | 19 | 86% (77-92) | 66% (55-76) | 90% (81-95) | 56% +-5 | 62% / 23% / 26% | 9 / 12 | 9 / 12 |
| 29 | 23 | 86% (77-92) | 66% (55-76) | 81% (71-88) | 69% +-4 | 55% / 42% / 43% | 7 / 11 | 7 / 11 |
| 30 | 18 | 86% (77-92) | 45% (35-56) | 55% (44-65) | 59% +-5 | 52% / 39% / 25% | 8 / 12 | 8 / 12 |

Floors (3.7): every tutorial house (11, 13, 14, 21, 22, 24) is at 95% or more on the test's base and on both
independent bases of the seed bases paragraph below (96.3%, 97.5%, 96.9%, 95.6%, 95.6% and 98.1% of 160 plays); street 2 is at 88% or more (house 17 at
89%) and street 3 at 85% or more (house 23 at 86%); the Sleepovers 20 and 30 are at 93% and 86% against 85% and 80%; the
breathers 18 and 27 win more often than the houses beside them (99% against 89% and 95%, 93% against 88% and 86%).
The curve targets of 3.7 are met only in part, because the floors bind: the goal player's moves used are 52% to 62% in
the houses of round 10 and 47% to 70% overall, and the greedy player's wins run 75% to 64% over street 2 (house 11 to
20) and 65% to 45% over street 3 (house 21 to 30) with dips and a rise at houses 13, 14 and 24; random play still wins
19% to 64% of the houses.

Seed bases. The table above and every tuning pass use the test's base (game seed `1000 + 7 s + h`, bot seed `31 + s`,
s = 0 to 79). A change is accepted on bases tuning never used: `61000 + 11 s + h` with bot seed `5003 + s`, and
`90001 + 17 s + h` with bot seed `777 + 3 s`, both 80 plays a house, and only when the independent point estimate
meets the floor. Round 11 gave houses 14 and 22 a move back (17 and 20 moves). Independent wins: house 14 155 of 160
(96.9%; with 16 moves 93.8%), house 22 153 of 160 (95.6%; with 18 moves 93.1%, with 19 moves 93.8%; MELT 5 in
house 22 won 98% but used 37% of its moves). Round 12 held the three houses the verify of round 11 found under their
floors on the independent bases to that rule: house 11 (the frost tutorial) has 19 moves and wins 154 of 160 (96.3%;
with 17 moves 91.3%, with 18 moves 92.5%; MELT 5 with 17 moves won 98.1% but used 40% of its moves), house 21 has 19
moves and wins 153 of 160 (95.6%; with 18 moves 93.1%), house 26 has 23 moves and wins 142 of 160 (88.8%; with 22
moves 84.4%, under its 85%). The other tutorial houses win 156 of 160 (house 13) and 157 of 160 (house 24).
`LV_LEFT2` and `LV_LEFT3` of houses 11, 12, 14, 15, 17, 21, 22, 23, 25, 26 and 29
follow the goal player's p50 and p85 over the three bases, so the table's column of the test's base can differ from
them by one. The goal player's 2+ Glint share in these houses is 49% to 61% on the test's base and 40% to 66% on the
two others; before it ranged 31% to 78%.

First plays, `--tune 80 --first-play --policies goal` on each tip house, the bot playing the pointer's move while a
pointer shows (it queues no leading B while a tip runs: B with nothing lifted ends a tip) and its own policy
otherwise. The tool before round 9 queued every move with that B, so it measured the scripted board with the tip
already skipped. `TIP_SEED` of T6 is now 1659 (the pointer has a move at step 1, found by a scan of seeds 1601 to 1660
that keeps a seed only if one exists) and of T7 1706, picked at 24 seeds for the win rate and a share of moves used
close to the seeded house's (59% against 51%). Round 10 re-seeded T2, T4 and T8 (1213, 1417 and 1830, from scans of 20
to 50 seeds at 24 plays) because followers earned a second Glint in 12% and 14% of first plays of houses 3 and 5, and
the first plays of house 10 that left the pointer in none of 40 (a seed keeps its place only if following, one off move
and one off move on the second step all reach 2+ Glints in about 40% or more, with wins of 95% or more: following 96%,
55% and 39% in T8; one off move 73% in T2 and 59% in T4). Round 11 re-seeded T1 (1101 to 1119, from a scan of seeds
1101 to 1124 at 80 plays: 1119 wins 100% with 50% used and 2+ Glints in 63%, as the seeded house 2 does with 48% and
61%; on the two other bases 100%, 52%, 63% and 100%, 51%, 63%, where 1101 had won 95% and 89% with 68% and 67% used
and 2+ Glints in 22% and 27%). A first play earns 3 Glints in none of 80 in most tip houses, in 37 of 80 in house 21 and
in 72 and 73 of 80 in houses 6 and 13 (about a third of the moves used), whose scripted boards give most of their match away: the
thresholds follow the replays of a house, not its first play, and a first play of those two houses is the
exception.

| House | Tip | Wins | Used | 2+ Glints |
|---|---|---|---|---|
| 1 | T0 | 100% (95-100) | 50% +-2 | 39% |
| 2 | T1 | 100% (95-100) | 50% +-3 | 63% |
| 3 | T2 | 100% (95-100) | 37% +-2 | 83% |
| 4 | T3 | 100% (95-100) | 51% +-1 | 83% |
| 5 | T4 | 100% (95-100) | 56% +-2 | 81% |
| 6 | T5 | 100% (95-100) | 31% +-2 | 94% |
| 7 | T6 | 100% (95-100) | 55% +-3 | 31% |
| 8 | T7 | 100% (95-100) | 59% +-3 | 60% |
| 10 | T8 | 100% (95-100) | 49% +-1 | 96% |
| 11 | T9 | 100% (95-100) | 49% +-3 | 71% |
| 13 | T10 | 99% (93-100) | 30% +-3 | 97% |
| 14 | T11 | 100% (95-100) | 58% +-4 | 49% |
| 21 | T12 | 100% (95-100) | 47% +-4 | 73% |
| 22 | T13 | 99% (93-100) | 49% +-3 | 67% |
| 24 | T14 | 100% (95-100) | 57% +-2 | 38% |

### Wave 3 (as built)

The Basket (three helpers, eight lane decorations, slot 22) with Granny Grate behind the counter; helpers used from
the pause menu; nights, the Wish List, candles and the star Parcel (slots 20 and 21); the suspended board (slots 26 to
53) with CARRY ON, the waiting door and a LEAVE HOUSE that keeps it; streets 4 and 5 (houses 31 to 50, sinking soot,
Lulu and WARM WINGS); T15 and the screen tips T22 to T30; `knitpurl`. Fifty houses in all.

- Compiled size **26,231 ops and 13,622 literal bytes**, inside the gate of 26,600 and 15,000 (369 ops and 1,378 bytes
  under). The step-by-step sizes are in 2.8. Compile time, warm minimum of 5, node 26, machine load 2: wasm EH 45.8 ms
  cold and 45.9 ms hot (budget 100), wasm2js 122.9 ms and 123.8 ms (budget 350); node 20, for information, 113.3 ms
  and 206.1 ms.
- Units per tick under the bot (the full test, the same on both node versions): mean 34,558 and peak 164,768, inside
  the 500,000 gate and the targets of 40,000 and 250,000. Milliseconds per tick: node 26 wasm EH mean 0.46, worst 2.3;
  node 20 mean 0.65, worst 3.2.
- Gates (the cart did not change in this block, and the plan edits after them are prose): the whole `warmlings_test`
  passes on wasm EH under node 26 (5 min 25 s) and node 20 (8 min 15 s); `--tips` passes on both committed modules
  under both node versions (node 26: 58 s on wasm EH and 3 min 26 s on wasm2js; node 20: 1 min 39 s and 11 min 17 s);
  `--hashes` passes on both modules under both versions. Native `console_headless_test` (Homebrew llvm, Release):
  3,089 checks, 0 failed, `golden: matches`. The committed modules were not rebuilt in this block; the test feeds the
  cart text to them, as in waves 1 and 2.
- Frame hashes at ticks 6,000 and 12,000 (tutorials off): `4a5028cd` and `3f6cc1b1`, equal on wasm EH and wasm2js,
  node 26 and node 20 (all four `--hashes` runs and the two full runs print the same line). At wave 2's landing they
  were `311fc79e` and `20bc27`. Nothing but this record pins them: the test prints the pair and `check_console_web.sh`
  compares the two modules' lines.
- The wave 2 fixtures W2A and W2B are pinned by section 14 of the test (6.4). Their first lane entry also writes slot
  23, the tip migration, which the design's list of writes (slots 20, 21 and 63) had left out: both fixtures lack bit
  21 of slot 23, and a save that has been through the migration writes only the three.
- Frames looked at, 1x and 3x, from the built cart on the committed wasm module, drawn by a render rig outside the
  repo with render-only state where a frame needs it: the Basket (layout B: entry, a helper, an owned decoration, a
  pick too dear), the Wish List (with a Parcel waiting too), the lane with its candle count and every decoration, T22,
  T23, T28 and T29 on the lane, T27 in the Basket, the HELPERS panel (milk, the reason line, breath, used), HEARTH
  BREATH armed and running, WISH DONE, a resumed board, the card's CARRY ON, its question and the other-house warning,
  T30, Lulu's befriend screen, and Lulu at every size beside GLASSBEAD with her on the board, the title, the lane and
  her album page.
- Two things came out of looking. The lane's screen-tip plate (T22, T23, T28, T29) sits at y 122 and slices the first
  hint line (decision 21); the Basket's plate (y 114) and the card's (y 54) are clear. And the built flower box
  overlaps the door's edge by a pixel and hangs 2 px past the wall at the zoom (decision 20 keeps it; option B floats
  beside the wall and option A overlaps the door more).
- Options for the user's eye (decisions 18 to 20), rendered in the real layout with the same lines as the built one:
  the Wish List's A (built), B and C cost 441, 456 and 461 ops with their helpers; the lane's candles A, B (built) and
  C cost 10, 30 and 77 ops; the decoration spots cost no ops.
- The other open decisions took the design's defaults: the Wish List's name WISH LIST, helpers from the pause menu,
  the fifth street in wave 3, A on another house's card closing a waiting board after the warning line, `NIGHT_HOUSES`
  3, `BREATH_MOVES` 3, screen tips in the TIPS book, the suspended board written once a move is spent, prices 160 to
  600, carried-over wishes, no wish marker on the lane, and a clump scrubbed on the hearth row dropping a Button.
- Not done for wave 3 and still open: the re-run of the night model of 3.4 on the built bot's counts (the prototype's
  scripts are scratch, with a stand-in for streets 4 and 5, and the model needs house tables regenerated from the
  built `LV_` tables, so the acceptance table of the design stays a prototype figure); the paired-seed report of the
  helpers' value (report only); and, for the integrator at the landing (6.5), the golden lines for `warmlings`, the
  rebuild of the committed modules and `console/web_module_inputs.txt`.

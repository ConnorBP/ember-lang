# EMBER BRAWL: the design

A fight between two for Ember Pocket: four fighters from the Ember world, a ladder of four fights and a king, one player. Complete and small.
A ladder takes eight to twelve minutes, a round half a minute.

| What | Where |
|---|---|
| Pictures: every screen; five stages with an exchange; every pose of each fighter; where blows reach | `docs/planning/ember_brawl/`: `screens.png`, `fights.png`, `flint.png` `kettle.png` `wick.png` `nix.png` `grate.png`, `boxes.png` |
| The fight in whole numbers: movement, blows, guard, the opponent's head, the ladder, players to test with | `docs/planning/ember_brawl/brawl_model.cjs` (Node, writes nothing) |
| Tables of the fight as Ember | `console/carts/ember_brawl/roster.ember`, **generated** by `node brawl_model.cjs data` |
| Figures, stages, HUD, every screen, sound as Ember | `console/carts/ember_brawl/*.ember` |
| Start logo | `assets/logos/ember_brawl/*.png`, `title_logo.ember` (made by `tools/make_title_logos.cjs`) |

`main.ember` in the cart's folder is a **look book** with invented numbers: LEFT and RIGHT turn the page, UP and DOWN change what it shows, A steps through the
poses, B through the colours. Open it first. **The builder replaces `main.ember` and adds the game; every other file is meant to stay.**

What the builder writes: `fight.ember` (the model's `step`), `head.ember` (the model's `think`), `render.ember` (poses, effects, camera), `game.ember` (rounds, ladder,
save), `screens.ember` (input on the cards), `practice.ember`, `main.ember`. Files stay under 600 lines.

---

## 1. What the player does

| Button | Does |
|---|---|
| LEFT, RIGHT | walk; **holding away from the rival is the guard** |
| UP, with LEFT or RIGHT | jump |
| DOWN | crouch; with away: the low guard |
| A | light blow: quick |
| B | heavy blow: slow, hurts |
| DOWN and A, DOWN and B | low light blow; sweep (low, fells) |
| in the air A, B | strikes from above |
| A and B together (3 ticks apart at most) | throw; X does the same where a pad has it |
| **forward and B, back and B** | the two specials |
| START | pause, with the list of moves |

No turns of the stick and no hidden inputs: a direction and a button, that is all. Everything a player can do stands in the pause menu.

**The question at every moment, and where the answer stands on the screen:**

1. **Far apart:** walk in, jump in, or let something fly? The rival's pose and what flies say what they are at.
2. **Near:** strike first, or guard and strike back? Light is quick, heavy hurts, a sweep goes under a standing guard, a throw through every guard.
3. **The rival winds up** (every blow has a pose of its own for it, and the dangerous ones a sign over the head): which answer? The sign shows it (section 3).
4. **After a guard:** now it is your turn, but only for a moment. Who waits loses it.
5. **A blow of yours touched:** let it grow into the next one? Against flesh always; against a guard it may open you.

---

## 2. One exchange, tick by tick

A blow has three parts: **wind-up** (nothing hits yet, the pose shows what comes), **the blow** (it can touch once), **the way back** (open to everything).
60 ticks are a second. Everything is `i64`; places and speeds are 1/16 pixel, `div` cuts towards zero like Ember.

| Rule | Number |
|---|---|
| Arena | 240 pixels wide, feet between 12 and 228; at most 128 apart, so both are always on the screen; the camera is `clamp((x0 + x1) / 2 - 80, 0, 80)` |
| A press is remembered | 8 ticks |
| Guard | hold away from the rival **while standing, walking or crouching**. Standing stops middle and high, crouching middle and low. No health is lost, only specials take a fifth, and a guard never loses the last point |
| **Fresh guard** | away was pressed at most 8 ticks before the blow: nothing lost at all, 5 ticks of holding instead of 7 to 16, and the attacker is thrown off for 12 ticks more. Rivals learn it only on the WILD ladder's upper steps |
| Chain | a blow that touched may turn into one of higher rank for 13 ticks: light, then heavy or sweep, then a special. A blow that grows out of another **skips a third of its wind-up**. Light goes on to light, too, but only when it hit, three in all |
| Worth in a chain | 100, 100, 85, 70, 60, 50 percent |
| A guarded light blow | 6 ticks more on the way back: hammering A against a guard is answered |
| Standing still when it lands | 4 ticks light, 7 heavy, 9 special, 3 guarded, 8 fresh. Both freeze; presses still count |
| Falling | sweeps, throws, most specials and the last blow fell: 26 ticks on the floor, 14 to get up, untouchable for 24 from there |
| Throw | not guarded; not against who is in the air, was just hit or just guarded |
| At the wall | the one who strikes is pushed back instead |
| A missed or guarded blow from the air | a stumble on landing: 5 to 10 ticks, 12 more if it was guarded |
| Two blows in one tick | both count |

One tick, in this order (function `step`): input; count down the freeze; state of each side; moving; keeping apart; both blows are looked at, then both count; what flies.

---

## 3. Every attack has an answer, and the screen shows it

| How it comes | Which | Answer | On the screen while a rival winds up |
|---|---|---|---|
| middle | light, heavy, most specials | guard, standing or low | the pose; no sign |
| **LOW** | sweep, LOST HAND, STAMP | low guard, or jump | **red sign, arrow down** |
| **ABOVE** | everything from the air, SLIP | stand and guard | **amber sign, a shield** (jumps show themselves) |
| **GRAB** | throw, LID CLAMP | jump, or hit first | **violet sign, arrow up** |
| flies high | FLICKER | duck under it, or guard | the flame |

**The sign shows the answer, not the danger** (`hud_sign`), so it can be obeyed without having learned it. It stands over the head from the first tick of the wind-up.
On the first two steps, and as long as ROMI CALLS is on in the title menu, the line at the foot says it in words, too (`hud_call`), in Romi's blue. From the third step on it
only speaks for a kind of blow that has hit the player twice in this fight.

The rival's wind-up is **longer on the first steps**: 12, 9, 6, 4, 3 ticks more on the five steps of the WARM ladder (light blows half of it, grabs always 8 more).
Measured in the model: on the WARM ladder no signed blow lands earlier than 19 ticks after its sign (0.3 seconds), on the first step 29. On the WILD ladder it is 15.
Blows that grow out of another are the exception: they come faster and carry the sign all the same.

---

## 4. The five

Numbers are wind-up / blow / way back in ticks, then harm. `roster.ember` has all of it (also reach, height, push), made by the model.

| | FLINT | KETTLE | WICK | NIX | KING GRATE |
|---|---|---|---|---|---|
| is | a hare in green, red scarf | a teapot with iron arms | a candle with a snuffer on a long pole | a ghost with two loose gloves | a stove with a crown and a beard of fire |
| plays | **fast** | **strong** | **far** | **tricky** | the king |
| health | 100 | 116 | 96 | 100 | 122 |
| forward, back (1/16 px a tick) | 29, 23 | 19, 15 | 20, 19 | 23, 23 | 17, 13 |
| light | 4/3/10, 5 | 7/3/12, 6 | 7/3/12, 4 | 5/3/11, 5 | 9/3/14, 6 |
| heavy | 11/4/19, 10 | 16/4/22, 14 | 15/4/21, 10 | 13/4/20, 10 | 22/4/26, 12 |
| low light | 4/3/10, 3 | 7/3/12, 5 | 7/3/12, 4 | 5/3/11, 3 | 9/3/14, 6 |
| sweep, LOW | 14/4/21, 8 | 17/4/24, 11 | 17/4/24, 8 | 15/4/22, 8 | 24/4/28, 12 |
| air light, heavy | 4, 8 | 6, 11 | 4, 8 | 4, 8 | 7, 12 |
| throw | 8/2/24, 11 | 8/3/26, 14 | 8/2/26, 11 | 8/2/24, 11 | 14/3/30, 15 |
| reach light, heavy, sweep | 24, 30, 27 | 28, 31, 29 | **35, 43, 43** | 29, 36, 30 | 33, 38, 37 |

| Special | Input | What it is | Numbers | Answer |
|---|---|---|---|---|
| SKITTER KICK (FLINT) | forward, B | runs in, kick first, 50 pixels | 13/12/20, 12, fells | guard: he stands open |
| STRIKE A LIGHT | back, B | straight up, nothing touches him at the start: against who jumps in | 4/10/16 after landing, 12, fells | guard, wait until he lands, strike |
| BOIL OVER (KETTLE) | forward, B | the pot runs; **one blow does not stop it** (it still hurts) | 19/14/32, 12, fells | guard, or two blows |
| LID CLAMP | back, B | a grab with long arms | 14/3/30, 18 | jump: the longest way back of all |
| FLICKER (WICK) | forward, B | the flame leaves his head and flies at 3 pixels a tick, 28 to 34 above the floor; one at a time | 16/1/32, 8 | **duck: it passes over who crouches** |
| FLARE | back, B | fire on both sides, throws far away | 8/8/24, 11, fells | guard; do not jump at him |
| SLIP (NIX) | forward, B | fades, a ring on the floor shows where he comes out behind you, he appears 12 ticks before he strikes from above | 34/6/24, 11, fells | walk away from the ring, or turn: hold the other way, standing |
| LOST HAND | back, B | a glove crawls over the floor at 2 pixels a tick; one at a time | 15/1/30, 8, LOW | jump it, or low guard |
| COAL SPILL (KING) | forward, B | a coal hops out of his door, 16 pixels high | 28/1/34, 11, fells | guard, or go in under a hop. **The door opens** |
| STAMP | back, B | a wave along the whole floor, 4 pixels a tick | 36/1/36, 13, LOW, fells | jump. **The door opens** |

**King Grate's one rule: the door in his belly.** Shut (bars, a dull glow; `DOOR SHUT` under his name): blows count half, light ones and what flies do not even stop him.
Open (bright fire, `DOOR OPEN`): blows count one and a half. It opens for 80 ticks with STAMP, from the 8th tick of COAL SPILL until 80 ticks after the coal has left, and for 60 after a heavy blow,
a sweep or a throw that ran its course. So hammering at him loses and guarding him wins: the whole ladder teaches what he asks for.

**The twin.** The fourth step is always your own fighter in ash and violet (`fig_dress(1, f)`). It has your moves and nothing else, so it asks what you have learned about yourself.

---

## 5. The opponent's head

It is a second player: function `think` returns buttons, and `step` treats them like the pad's. **It never reads your buttons.** It sees what can be seen (state, move, place), and that
late; it answers a share of what it sees; a share of the answers is wrong; and it remembers what you do.

| Level | sees after | answers | wrong | strikes back after a guard | rests between ideas | chains | longer wind-up | knows a move after |
|---|---|---|---|---|---|---|---|---|
| 0 (WARM 1) | 28 ticks | 25 % | 45 % | 12 % | 46 to 91 | 0 % | 12 | 7 times |
| 1 (WARM 2) | 24 | 36 % | 34 % | 28 % | 36 | 15 % | 9 | 5 |
| 2 (WARM 3) | 21 | 48 % | 25 % | 42 % | 28 | 35 % | 6 | 2 |
| 3 (WARM 4, WILD 1) | 19 | 55 % | 20 % | 50 % | 25 | 45 % | 4 | 2 |
| 4 (WARM 5, WILD 2) | 18 | 56 % | 18 % | 50 % | 26 | 45 % | 3 | 2 |
| 5 (WILD 3) | 15 | 72 % | 10 % | 74 % | 15 | 76 % | 0 | 2 |
| 6 (WILD 4) | 14 | 78 % | 7 % | 82 % | 12 | 86 % | 0 | 2 |
| 7 (WILD 5) | 13 | 85 % | 4 % | 90 % | 10 | 95 % | 0 | 2 |

**Memory** (`aMem`): each move of yours it sees counts up to 8 and fades by one every 4 seconds; each point makes it answer 5 percent more often, and once it *knows* a move it waits on guard
for just that one, walks up to who only throws things, and strikes back with a whole chain. That is why one move alone gets nobody past the third step, and why the second move you learn is worth so much.
Memory lasts for the fight, not for the ladder.

`LIKES` gives each its manner: the distance it wants and how often it takes which move. FLINT jumps and dashes, KETTLE walks up and grabs, WICK stays at 42 pixels and lets the flame fly, NIX slips and sends the glove.

### What that gives (model, 60 climbs each; steps of five won, in brackets who wins the whole ladder)

| Player | FLINT | KETTLE | WICK | NIX | WILD, with FLINT |
|---|---|---|---|---|---|
| stands there, or holds one arrow | 0 | 0 to 0.1 | 0 | 0 | 0 |
| hammers A or B without walking | 0 | 0 | 0 to 0.1 | 0 to 0.1 | 0 |
| walks up, one move only (the best of the nine) | 1.0 | 0.8 | 1.0 | 1.0 | 0.6 |
| first evening: sees late, answers 40 percent, a third of it wrong | 1.3 | 1.9 | 1.8 | 1.6 | 0 |
| second evening: 65 percent, a fifth wrong, strikes back, two-blow chains | 3.4 (8 %) | 3.6 (10 %) | 3.2 (8 %) | 3.6 (22 %) | 1.0 |
| guards and strikes back | 4.6 (58 %) | 4.5 (53 %) | 4.9 (95 %) | 4.8 (83 %) | 2.5 |

Over 300 climbs with each of the 36 pairs of fighter and move (10,800) **no single move wins more than two fights**. With the opponent's guard switched off (`noguard`), 31 of the 36 do.
These are climbs without a second try; the game gives as many as you like, at half the score each.

This is the difficulty curve: the first step is won by hitting at all, the second by guarding sometimes, the third asks for a second idea (it knows the first), the fourth knows your fighter, the king
asks for patience. If four of five people lose the first fight by hand, raise level 0's rest to 56 and leave the rest alone.

---

## 6. The ladder

| You | Step 1 | 2 | 3 | 4 | 5 |
|---|---|---|---|---|---|
| FLINT | KETTLE | WICK | NIX | twin | KING GRATE |
| KETTLE | WICK | FLINT | NIX | twin | KING GRATE |
| WICK | KETTLE | FLINT | NIX | twin | KING GRATE |
| NIX | KETTLE | WICK | FLINT | twin | KING GRATE |

Everybody fights at home (stage = the rival's number), the twin at yours. Stage and tune change with every step.

| Stage | Moves | Tune (`au_stage`) |
|---|---|---|
| 0 THE LANTERN FAIR, FLINT's | the big wheel turns, rockets burst, lanterns sway | quick, dancing |
| 1 THE GREAT KITCHEN, KETTLE's | pans swing on the rail, two pots steam and lift their lids, fire in the stove | an oom-pah of pots |
| 2 THE CANDLE CHAPEL, WICK's | the round window turns its colours, three rows of candles flicker | bells, slow |
| 3 THE MOON ATTIC, NIX's | clouds pass the moon, the clock's pendulum swings, books fly, a bat now and then | low drums |
| 4 THE FURNACE HALL, KING GRATE's | flames behind him, sparks rise, chains sway | hard and fast |

In all five a row of onlookers breathes and looks; when a heavy blow lands they hop, pans swing wider, books jump, flames leap (`cheer` = 40, counted down).

**Two ladders:** WARM from the start (levels 0 to 4); WILD (levels 3 to 7) once the king has fallen on WARM with anybody. No other difference.

---

## 7. A fight from start to end

1. **Card NEXT** (`card_next`): the row of five heads: who is beaten (dark, ticked), who comes now (amber frame), who waits. The two slide in at double size, name against name, and **one thing to
   know about the other** with what helps in Romi's blue. A.
2. **ROUND 1** (`hud_banner(0, 1, t)`, 50 ticks), **FIGHT!** (30 ticks). You can walk from the first tick and strike from FIGHT! on. The clock starts there.
3. **The round.** 60 seconds, best of three. HUD: health (red shows what the last blow took and shrinks after 30 ticks, 1 point a tick), names, flames for rounds won, seconds, red under ten.
   At the foot: `STEP 2 OF 5` and `NEXT: NIX`, always. On the last step THE LAST FIGHT.
4. **Marks:** a burst where the blow lands (`S_HIT_S`, `M`, `L` by rank), a white crescent on a guard, a star and FRESH! on a fresh one, dust on landing and dashing, the counter from two hits on (`hud_chain`).
   The one who is struck is white for 2 ticks (`fig_dress(2, f)`) and trembles by a pixel during the freeze. Sparks, never blood. The picture shakes by 2 pixels for 6 ticks when a special or the last blow lands.
5. **K.O.:** the last blow freezes for 14 ticks, then 40 ticks at half speed, banner K.O. The winner's pose after 60. FLAWLESS if nothing was lost. After 130 ticks the next round.
   **TIME:** more health wins the round (share of the full bar). Equal: DRAW: ONCE MORE, the round is played again; the second draw goes to the rival.
6. **Won:** YOU WIN, then `card_points`: each line counts in, then **who comes next**, large.
   Points of a fight: health left in the rounds you won x 5, seconds left x 5, longest chain (n - 1) squared x 50, fresh guards x 50, flawless rounds x 500.
7. **Lost: `card_why` says why.** Five bars: what plain blows, low ones, strikes from above, throws and flying things took (`took` in the model, over all rounds of the fight); the worst is red, and Romi says what helps against
   just that. A: once more, at half the score. B: leave the ladder; the best step is kept.
8. **The king falls:** `card_ending`, two lines for each fighter, the score; the first time also THE WILD LADDER IS OPEN. Then the title.

Pause (START): `card_moves` of your fighter; RIGHT shows the rival's, LEFT yours again, A goes on, B asks LEAVE THE LADDER? (`ask_box(1, sel)`, NO is preselected). The fight stands still, music paused.

### Which pose when (`figures.ember`, `WIND_POSE`, `HIT_POSE` in `roster.ember`)

| State | Pose |
|---|---|
| standing; walking | IDLE0, IDLE1 every 14 ticks; WALK0, WALK1 every 8 |
| crouching; jumping | CROUCH; JUMP |
| holding away while the rival is in a move | GUARD, or GUARDL when low: the player must see that the guard is up |
| a move, t below its wind-up | the wind pose |
| a move after that | the hit pose for the blow and half of the way back, then the wind pose again |
| guarding, struck, thrown up or held | GUARD or GUARDL, HURT, FALL |
| on the floor, getting up, stumbling (`late` 3) | DOWN, CROUCH, CROUCH |
| throwing | GRAB for 18 ticks, then HHIT |
| SLIP | S1WIND (half gone) 6 ticks; nothing, and `S_RING` on the floor at `goal`; from 12 ticks before the blow HWIND; then S1HIT |

Draw the one who strikes last. `fig_draw` loads a pose's tiles only when it changes. The open door is drawn over the king at `DOOR_AT` for his pose (see `page_fight` in the look book), except when he falls or lies.
Things that fly: `S_BOLT`, `S_HAND`, `S_COAL` (hops: `sy` of the model), `S_WAVE`, two pictures each, 5 ticks a picture.

---

## 8. Practice: every move once

Thirteen tasks at the foot of the screen (`hud_task`), one after the other, in the kitchen, against KETTLE (against FLINT, if you are KETTLE). He stands still and strikes only when a task needs it; nobody loses health for good.
What to do stands in white, how in Romi's blue, and the tick comes the moment it was done.

| # | Task | Done when |
|---|---|---|
| 1 | walk up | 40 pixels apart or less |
| 2 to 4 | A; B; DOWN and B | that blow hit |
| 5 | strike from the air | move 5 or 6 hit |
| 6 | throw | it holds |
| 7, 8 | forward and B; back and B | the move began (NIX's and WICK's must not need a hit) |
| 9 | guard | his heavy blow (wind-up 40) was guarded |
| 10 | a red sign | his sweep (40) was guarded low or jumped |
| 11 | a violet sign | his LID CLAMP (45) missed because you jumped |
| 12 | a fresh guard | one happened; he strikes every 90 ticks |
| 13 | A, B, forward and B | a chain of three |

SELECT skips a task. After the last: ALL THERE IS TO KNOW, and the title. The practice is offered once by itself: before the very first ladder (`ask_box(0, sel)`).

---

## 9. Every screen

| Screen | Function | Colours, bank (slots 40 to 63) | Buttons |
|---|---|---|---|
| Title | `card_title` | `pal_menu`, `title_logo_load` | UP, DOWN, A; LEFT, RIGHT changes WARM and WILD on the first line once WILD is open |
| Who fights | `card_pick` | `pal_menu` | LEFT, RIGHT, A, B |
| Next | `card_next` | `pal_menu` | A |
| Fight | section 7 | `load_stage(st)` | section 1 |
| Pause, how to fight | `card_moves(f, paused)` | as it is; `pal_menu` from the title | A, B, LEFT, RIGHT |
| Points | `card_points` | `pal_menu` | A (first press shows all lines) |
| Why | `card_why` | `pal_menu` | A, B |
| Ending | `card_ending` | `pal_menu` | A after 90 ticks |
| Records | `card_records` | `pal_menu` | B |
| A question over any of them | `ask_box`: first time, leave the ladder, a new ladder over the one under way | as it is | UP, DOWN, A, B = no |

Sprite slots: 0 to 3 the player's pose, 4 to 7 the rival's, 8 to 36 what flies, bursts, signs, Romi, heads (`art_common`, once at the start and on a hot swap), **40 to 63 a bank** each screen loads when it opens.
After a hot swap call `fig_forget()`.

Colours: twelve slots never change, four belong to the stage. The first `palette(` in `colours.ember` must stay the menu's: the logo tool reads it. **Slot 15 is Romi's**: their wings and what they say. Nothing else uses it.
Every figure has a dark edge all round, and against its stage at least half of the body stands out by 2:1 or more; the king's hall has a lighter iron for that reason.

Romi is the judge: they hover over the ring (`romi(80, 22, ...)`), look at who struck last, and speak only at the foot of the screen.

---

## 10. The first two minutes

- **0:00** The fists meet over the title, sparks. Below, two fighters spar; every four seconds another pair. THE LADDER is preselected.
- **0:04** A. FIRST TIME HERE? PRACTICE, TWO MINUTES, or FIGHT AT ONCE. Say FIGHT AT ONCE.
- **0:07** WHO FIGHTS? FLINT, twice life size, three bars, three short lines. RIGHT shows the others. A.
- **0:14** The ladder: five heads in a row, KETTLE in the frame. KETTLE GRABS WHO ONLY GUARDS. A VIOLET SIGN? JUMP. A.
- **0:18** ROUND 1. FIGHT! KETTLE walks up slowly. A hits, A hits again: 2 HITS. B by accident after it: 3 HITS, GOOD. The first chain was found by hammering, and that is meant.
- **0:28** KETTLE lifts a fist over his head for half a second. It lands: 14. The next time the player holds away, and it only pushes.
- **0:36** A red arrow over KETTLE, at the foot IT COMES LOW! HOLD DOWN AND BACK. Too late the first time.
- **0:45** The second time the low guard holds, and KETTLE stands there with an arm stretched out. A, B, forward and B: he flies. The onlookers hop.
- **0:52** K.O. One flame lit. **1:00** ROUND 2; the same again, better.
- **1:30** YOU WIN. HEALTH, SECONDS, CHAIN count in. NEXT: WICK, large.
- **1:38** Another stage, another tune, somebody who strikes from twice as far: DUCK UNDER THE FLAME, GET CLOSE.
- **2:00** The first defeat, most likely, and the page that says: WHAT FLIES took 60. THE FLAME FLIES HIGH: DUCK. A: once more.

What brings the player back: the page that names one thing to do better; four fighters who ask for different hands; the king's door; WILD; eight marks of KING on the records page; the best score by fighter.

---

## 11. Sound

`audio.ember` is finished: `au_title`, `au_select` (menus), `au_stage(st)`, stingers, effects; call `au_tick()` every tick. `au_intensity`: 0 at the start of a round, 1 when somebody is under half, 2 under a quarter or ten seconds left,
3 in a third round under a quarter. Checked: every tune plays.

| When | Call |
|---|---|
| a blow begins: light and heavy; jump; landing | `sfx_whiff(0)`, `(1)`; `sfx_jump`; `sfx_land` |
| it hits: rank 1, 2, 3; it fells | `sfx_hit(0)`, `(1)`, `(2)`; `(3)` |
| guarded; fresh | `sfx_block`; `sfx_block` and `sfx_coin` |
| throw takes hold; chain of 2 and more | `sfx_throw`; `sfx_combo(n)` |
| FLICKER and COAL SPILL, SKITTER KICK, STRIKE A LIGHT and FLARE, SLIP and LOST HAND, LID CLAMP, STAMP, what flies lands, BOIL OVER | `sfx_special(0)` to `(7)` in this order |
| a sign appears | `voice(1, 5); tone(880, 1320, 60)` LOW, `(1320, 880, 60)` ABOVE, `(660, 660, 90)` GRAB: three sounds that can be learned |
| ROUND n, FIGHT!, K.O. | `sfx_round(n)`, `sfx_fight`, `sfx_ko` |
| round won, lost; fight won; ladder left; king beaten | `au_stinger(0)`, `(1)`, `(2)`, `(3)`, `(4)` |

---

## 12. Save, scoreboard, speed, tests

Save (64 slots; 54 to 57 belong to the test harness, 58 to 63 to the scoreboard):

| Slot | What |
|---|---|
| 0, 1 | magic 0x45424C, version |
| 2 | bits: WILD open, first-time question asked, practice done, Romi calls off, last heat |
| 3 | fighter last chosen |
| 4 | ladder under way: 0 none, else step 1 to 5; + 8 for WILD; + 16 x fighter |
| 5 | its score so far |
| 6 | longest chain ever |
| 7 | what the ladder under way is worth on the scoreboard, and the tries lost since (`board.ember`) |
| 8 to 23 | `rec`: per fighter WARM step, WARM score, WILD step, WILD score (step 6 = the king fell) |
| 24 | checksum (a wrong one starts a new save; every number is clamped after loading) |
| 25, 26 | this player's best number on WARM and WILD while the board was open (outside the checksum: only decides whether the name opens by itself) |

Saved before and after every fight, so GO ON on the title returns to the card NEXT. A console switched off during a fight counts as a lost try: slot 5 is halved when the fight starts and put right when it ends.

- **Scoreboard** (open since 2027-01-01, section 15): boards `main` (WARM) and `wild`. The number is 100,000 for every fight won and the points of those fights.
- **Speed:** the look book's fights (stage, two figures whose tiles change, HUD) take 0.28 to 0.39 ms a tick on the handheld, p99 0.7 ms, up to 31,000 units (level 2, all five stages). The limit is 8 ms. No shader, no light plane.
- **Size:** the art is 180 KB of the cart's text.
- **`console/tests/ember_brawl_test.cjs`:**
  1. The cart's `step` and `think` equal the model's: both load the same seed (the model's generator `rnd`, not the console's), 3,000 ticks for each of the 25 pairs, places, health, state, move the same at every tick.
  2. A bot that guards and strikes back (`person` with slow 16, sees 90, wrong 8, strikes 95, chain 2) wins the whole WARM ladder by buttons on fixed seeds, with each fighter, from the title to the ending; the save holds it.
  3. For every fighter: one button held or hammered, and each of the nine moves alone (`only(w)`), loses by the third fight. **Control: with the opponent's guard off this check must fail.**
  4. No signed blow of a rival lands on the WARM ladder less than 18 ticks after its sign, chains left out.
  5. Every practice task can be done, with every fighter.
  6. Leave and go on: step, score, records survive; random input for 60,000 ticks never traps; a damaged save starts a new one.
- `title_logo_test`: the game is listed under SHARES, slots 40 to 63 are a bank.
- Registering a game touches many lists: `grep -rn wildfire_karts` outside its folder shows them; the number of games is in `console/tests/bundled_games.txt`.

---

## 13. Order of work

1. `fight.ember`: `step` for two fighters, player against one who stands still, on stage 0, poses from section 7. Test 1 for `step`.
2. `head.ember`. Watch two heads fight at levels 0, 4 and 7: it must look like a fight before anything else is added.
3. Signs, calls, bursts, chain counter, banners, rounds. 4. Ladder, cards, why page, save. 5. The king's door. 6. Practice. 7. Sound. 8. Tests, registering, handheld.

Balance is the model's: change it there, run `node brawl_model.cjs`, `node brawl_model.cjs pairs`, write `roster.ember` again. Never by hand in the cart.

## 14. Left for later

Two players; four more fighters (COIL, TUCK, CLINKER, CAIRN from the karts); playing the king; a throw that can be broken; a second special line with a meter; replays; a daily rival.

## 15. The scoreboard, and how hard the ladder is (2027-01-01)

**The number** (`board.ember`; the list shows it as `KING 06355` or `3 WON 04120`): 100,000 for every fight won, and on top of it the points of the card POINTS.

- **How far** comes first: a fight more beats any points (they stop at 99,999).
- **How cleanly, how fast** decide among those who came as far: health, flawless rounds, the chain, the seconds left. A lost try halves the points that go on, as it halves the score.
- It is taken at each fight won. What is lost afterwards takes nothing away, so one more try never costs anything.
- **Fresh guards count ten a fight at most.** Who is ahead and then only taps the guard until the time is over gets 33 of them a fight (the middle; up to 77) where the same player who fights gets 4:
  without the limit that was worth twice the points of good play. The score on the cards is as it was; where the two differ the ending shows both.
- A ladder is sent once: when the king falls, when it is left (with at least one fight won), or when a new one is begun over it. The name opens by itself only for a new best of this player.

**How hard it is.** 720 climbs by the model (the cart plays the same fights to the tick: `console/tests/scoreboards/pars/pin.cjs`), fifteen with each of the four fighters, without a second try; made by
`node console/tests/scoreboards/pars/calibrate.cjs . web/console/ember_console.js ember_brawl`, recorded in `console/tests/scoreboards/pars.json`:

| Player | Fights won of five, by step: percent of those who got there | King | A fight, seconds (10, 50, 90 %) | The number, middle |
|---|---|---|---|---|
| WARM: presses anything | 100, 85, 12, 0 | 0 % | 60, 82, 124 | 201,650 |
| WARM: first evening | 97, 79, 15, 14, 0 | 0 % | 70, 94, 146 | 201,325 |
| WARM: reads the signs | 100, 100, 83, 64, 9 | 5 % | 57, 82, 149 | 403,210 |
| WARM: guards and strikes back | 100, 100, 100, 98, 69 | 68 % | 44, 80, 126 | 505,905 |
| WILD: first evening | 0 | 0 % | 59, 80, 119 | nothing |
| WILD: reads the signs | 68, 17, 0 | 0 % | 57, 86, 141 | 100,815 |
| WILD: guards and strikes back | 98, 93, 67, 73, 26 | 12 % | 44, 85, 164 | 303,675 |

With as many tries as it takes (twenty at most): who reads the signs beats the king every time, after three lost fights and a quarter of an hour (the middle); who plays as on the first evening stays at the third
fight (15 % come through to the king in forty minutes). On WILD four of five good players reach the crown in twenty tries, and of those who only read the signs none.

- **Where one loses:** the beginner at the third fight, by plan: it is the first rival who knows a move after having seen it twice. Who reads the signs loses to the king. On WILD the first step is already the fourth of WARM.
- **What takes the health:** plain blows half and more, what flies a sixth to a third, strikes from above a tenth, low ones and throws the least: the signs work.
- **A beginner who presses anything gets exactly as far as one who tries** (two fights). That is kind for the first minutes, and no single button gets anybody anywhere (section 5).
- Nothing of this is broken, so nothing was changed. If the third fight is felt as a wall, the number to turn is `KNOWS[2]` of the model (2, the step before it has 5). Tried with 3: 20 % of the
  beginners get past it instead of 15, 95 % of those who read the signs instead of 83, and one move alone still wins two fights at most.


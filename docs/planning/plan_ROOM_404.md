# ROOM 404 — Full Game Design & Technical Blueprint

> Target: **Ember Pocket** (`160×144`, 16-color indexed palette, custom loop-free `@shader`, multi-section `music()`, persistent `save()`/`load()`, optional analog stick).
> Deliverable: `console/examples/games/room_404.ember` (standalone cart, zero external assets, zero dynamic string allocations).
> Scope: Rich **15–20 minute** first-run 2.5D psychological/sensory mystery adventure with **high replayability** (4 respectful endings, 2 hidden Moth Stamps, dynamic hallway escalation, and choice-reactive echoes).

---

## 1. High Concept, Tone & Representation Guardrails

**Logline.** During one late-evening autumn storm, the fourth floor of a stark monochrome apartment building slips out of time. Doors repeat, every clock reads `9:14`, and the neighbors blur into smooth, blank-faced conformity—until you stop reciting polite scripts long enough to notice a pattern, honor your limits, or meet someone honestly.

**Core cast & anchors.**
- **Nora** (`APT_401`): observant resident wearing a **vivid copper-red scarf** (`#c84437`, glow `*1`) that trails behind her across the floor plane—one spark of warmth against ink-and-paper rain.
- **The Moth Jar** (special-interest anchor in `APT_401`): a glass terrarium on a wooden shelf cradling two pale-amber moths (`#f4b24e*4` / `#ffe399*5`). Inspecting it restores energy, softens overload, and casts the warmest glow on Floor 4.
- **Alter Ego** (trailing silhouette): Nora's tired self-protection trailing roughly 14–16 frames behind her path. Not a monster or villain—it offers short, guarded guesses (*"smile more"*, *"too loud"*, *"act normal"*, *"just leave"*) that protect in the moment while keeping you behind glass.
- **Ms. Halvorsen** (`APT_402`): quiet neighbor with a wall of clocks and a shortwave radio. Starts smooth and blank-faced; opens into warm, lined, human clarity once Nora drops the polite script.
- **The Host** (`APT_403`): loud center-table host reciting rehearsed pleasantries while bright glare and overlapping chatter pile up Sensory Load.
- **The Coat-Rack Guest** (`APT_403`): quiet guest resting beside the coat rack away from the glare—a gentle Double Empathy confidant who rewards stillness and honesty.

**Core design pillars.**
- **Social skills as compact tokens**: pick 1–2 word mood-aware gestures instead of scrolling dense prose menus.
- **Perceptual shifts, never unfair sabotage**: lighting, palette, shader bands, and audio reflect sensory and masking states cleanly—never random control locking, inverted buttons, or unreadable text.
- **Bidirectional empathy**: communication friction belongs to the gap between two styles, never to a defect inside Nora.
- **Delayed masking cost**: rehearsed scripts solve loud moments neatly and bank an echo bill that lands later in the quiet hallway.
- **Accessibility woven into the aesthetic**: Calm Mode is a first-class feature from frame one with zero ending or stat penalty.

**Respectful representation guardrails.**
- **Shutdown / Drift** is framed as a **protective pause behind thick glass**, never as "sanity damage," "going crazy," or a game-over fail state.
- Masking is portrayed honestly as skilled, exhausting effort—never moral failure, and *never* the "good" or "cured" path.
- Zero "savant / robot / burden" tropes. Zero inescapable strobing (`< 3 Hz` always, static in Calm Mode), zero harsh screen shake when Calm Mode is ON, zero piercing high-pitched audio spikes.
- None of the four endings suggest "becoming normal." Rest, quiet boundaries, and mutual clarity are all valid wins.

---

## 2. Diegetic Onboarding ("Tutorial Without a Tutorial")

No modal tutorial walls, no multi-page control manuals, and no freezing the player for lecturing popups. The **first 90 seconds** inside `APT_401` and `HALL_4F` teach every verb through framing, warm light, proximity icons, and gentle retiring badges.

### First-90-Seconds Beat Map

| Time | Room | Visual / Audio Cue | Action Taught | Feedback & Retiring Rule |
|---|---|---|---|---|
| `0:00–0:10` | **Title** | Soft ink rain, warm glowing Moth Jar off-center, quiet `main` pulse; two crisp menu rows (`ENTER` / `CALM: OFF`). | **Calm Mode** (`SELECT` or row toggle) | Persists immediately to `save(1)`. Zero penalty label; switching dims glow shimmer immediately on the title preview itself. |
| `0:10–0:25` | `APT_401` | Nora spawns mid-room beside her trailing copper scarf (`x=58, z=56`). Warm amber spotlight pools on the **Moth Jar** to her left; cold rain streaks run down the back window; subtle converging floor seams invite depth walking. | **X/Z Depth Movement** (`D-pad` or Left Stick) | Faint floating micro-arrows appear around Nora's feet *only* if idle for 3 seconds, retiring permanently after moving `>= 12px` in X and `>= 10` in Z. Contact oval shrinks with depth (`z`). |
| `0:25–0:42` | `APT_401` | Reaching the Moth Jar shelf lights up a crisp un-dithered **`[A]`** chip above the jar (`light(100)`). | **`[A]` Interact & Moth Jar Anchor** | Pressing `A` flutters both moths (`SPR_MOTH_A/B`), triggers warm chord + `SPOONS FULL` soft pulse, and plays a 2-line quiet observation (*"Two moths. Warm glass." / "My breath catches up."*). `[A]` cue retires from the shelf for a calm beat and reappears softly whenever approaching again. |
| `0:42–0:55` | `APT_401` | Stepping toward the door (`z <= 12`, near `DOOR_401`) lights the doormat and **`[A]`** glyph; optional desk note sits mid-right (`z=36`) with a warm highlight speck. | **Doorway Step-In** & **Optional Inspect** | Pressing `A` at the door swings the door leaf open to dark stairwell depth, scales Nora slightly inward, dips smoothly toward `C_INK`, and spawns her into `HALL_4F` at `z=22`. |
| `0:55–1:12` | `HALL_4F` | First loop reveals the cold overhead fluorescent, elevator stuck on `4`, bulletin board, bench (`z=48` — Nora naturally walks *behind* or *in front*!), and crooked copper-red **`404`** plate. A tiny corner **`[SEL]`** tab badge blinks once beside the top-right HUD chip. | **Notebook (`SELECT`)** | Opening `SELECT` reveals the crisp un-dithered two-tab card (`SKILLS` / `CLUES` + Stamp pips). Once opened once, the blink retires permanently (leaving a quiet static `SEL` label in the HUD). |
| `1:12–1:30` | `HALL_4F` → `APT_402` | As Nora pauses beneath the humming `4F` fluorescent (or steps into `403` later), once **`Sensory Load >= 35`** (or `Shutdown` begins), a gentle un-dithered **`[HOLD B]`** grounding badge fades in near the bottom-left corner with a faint amber pulse dot. | **Stimming / Grounding (`B` hold)** | Holding `B` tucks Nora into `SPR_HERO_GROUND`, swells an amber `light()` halo around her scarf, eases `music_tempo()` down, and visibly drops Load/Strain. After **1 successful grounding breath (~1.5s)**, the badge **retires cleanly** (reappearing softly only if Nora hits full Shutdown without grounding again). |

**Onboarding guardrails.**
- Every prompt is `<= 8` characters (`[A]`, `[SEL]`, `[HOLD B]`).
- Zero locked inputs during onboarding—players can inspect the desk, pet the quiet, walk right out into `4F`, or explore `402`/`403`/`405` in any order.
- Re-reading the desk note in `APT_401` always serves as an *optional* diegetic control postcard without ever interrupting the first-time walk.

---

## 3. 2.5D Depth Architecture (`160×144`)

Every room uses a **trapezoidal side-view floor plane** tuned to `room_404.ember` (`constexpr`-verified integer projection):

- **Controls**: `LEFT`/`RIGHT` move along **X** (`WX_MIN = 12 .. WX_MAX = 148`); `UP`/`DOWN` move along **Z** (`Z_MIN = 4 .. Z_MAX = 96`, `0` = back wall, `100` = foreground edge). Optional left analog stick `stick(0, 0)` / `stick(0, 1)` steers smoothly; D-pad is read only while stick axes are `0`.
- **Camera framing**: `y = 0..14` locked top HUD strip (`HUD_H = 14`), `y = 14..24` ceiling band (`WALL_TOP = 24`), `y = 24..78` back wall & upper architecture, `y = 78..124` walkable trapezoidal floor plane, `y = 124..144` foreground baseboard / dialogue dock reserve.

### Projection Formulas (Synced with `room_404.ember`)

```text
y_screen(z)    = 78 + (z * (124 - 78)) / 100              // y in [78..124]
half_span(z)   = 62 + (z * (80 - 62)) / 100               // half-width in [62..80] (124px..160px)
x_screen(x, z) = 80 + ((x - 80) * half_span(z)) / 80      // center locked at x = 80
shadow_w(z)    = 8 + (z * 4) / 100                        // contact oval widens gently toward camera
```

### Painter Depth Layers & Hardware `zmode()` Option

1. **Pass 0 — Background (`z = -1`)**: Ceiling, rain windows, back wall plaster, door frames, clocks, posters, bulletin board, baseboard.
2. **Pass 1 — Floor Plane (`z = 0`)**: Converging perspective tile/board seams, doormats, warm pooled `light()` reflections.
3. **Pass 2 — Depth-Sorted Midground & Actors (`z = 1..100`)**: Sorted strictly ascending by `z` foot position so **Nora**, the **Alter Ego**, and NPCs walk naturally *behind* and *in front of* every prop:
   - `APT_401`: Moth Jar shelf (`z=18`), desk & note (`z=36`), low bed / armchair (`z=74`), potted fern (`z=64`).
   - `HALL_4F`: Doors `401`–`405` (`z=6`), radiator / bulletin board / payphone (`z=14`), hallway bench (`z=48`), foreground stairwell railing (`z=82`).
   - `APT_402`: Clock wall (`z=6`), shortwave radio desk (`z=34`), Ms. Halvorsen (`z=42`), low armchair (`z=74`).
   - `APT_403`: Coat rack & Coat-Rack Guest (`z=18`), frozen clock `9:14` (`z=6`), Host & back guests (`z=30`), long dining table (`z=54`), foreground guest chairs (`z=78`).
   - `LAUNDRY_405`: Copper riser pipe (`z=10`), 3 spinning dryers (`z=24`), fuse box (`z=14`), lost-and-found box (`z=38`), folding table (`z=58`), rolling basket (`z=68`), foreground counter rail (`z=84`).
   - `ROOM_404`: Rain-lashed parapet & storm sky (`z=0`), doorway arch (`z=10`), 3 Memory Echo markers (`z=28, 44, 60`), Alter Ego mirror pedestal (`z=22`), foreground roof guardrail (`z=86`).
4. **Hardware depth option (`zmode`)**: Static foreground railings or door jambs may optionally use `zmode(1)` (`WRITE`) with actors using `zmode(3)` (`WRITE|FRONT`) for pixel-exact foot clipping. **Always call `zmode(0)` before Pass 4 (UI)** and `cls(c); zmode(0); zclear(0);` at frame start.
5. **Pass 3 — `@shader room_mood` via `shade()`**: World mood grading, ordered Bayer ink dither, gentle fluorescent banding (`calm == 0`), strain vignette, Shutdown glass tint.
6. **Pass 4 — Crisp UI (`light(100)`, `zmode(0)`)**: HUD bar, `[A]` prompts, retiring badges, dialogue box, portraits, choices, Notebook, Pause, Title, and Ending cards. **Never shaded or dithered.**

---

## 4. Floorplan & Full 3-Act Structure (15–20 Minutes + Replayability)

```text
         [ 404: Storm Roof Landing (Act III) ]
                         |  (4-0-4 pipe code OR trust/threshold choice)
  [401 Quiet Apt] --- [4F Hallway Loop] --- [405 Laundry Room]
   (safe hub / Act I)   |             |      (pipe rhythm / Act II)
                 [402 Halvorsen]  [403 Dinner]
                 (Act I empathy)  (Act II masking)
```

### Pacing Budget (First Thoughtful Playthrough)

| Act | Beat | Rooms | Target Duration | Core Emotional Arc |
|---|---|---|---:|---|
| **Act I** | Safe Setup & Onboarding | `APT_401` | `1:30–2:30` | Quiet safety, warm Moth Jar, gentle rain |
| **Act I** | Hallway Loop Stage 0 → 1 | `HALL_4F` | `1:30–2:00` | Mild uncanny stillness; stuck `4`, crooked `404` |
| **Act I** | Ms. Halvorsen Multi-Beat + Radio | `APT_402` | `2:30–3:30` | Guarded fog → Double Empathy click → warmth |
| **Act II** | Dinner Party & Coat-Rack Confidant | `APT_403` | `3:30–4:30` | Sensory friction, delayed debt, quiet ally |
| **Act II** | Hallway Echo & Escalation Stages 2–3 | `HALL_4F` | `1:30–2:00` | Delayed bill lands; payphone & lamps shift |
| **Act II** | Dryers, Fuse Box & `4-0-4` Pipe Puzzle | `LAUNDRY_405` | `3:00–4:00` | Steady rhythm, tactile calm puzzle, lost moth |
| **Act III** | Walkable Storm Landing & Memory Echoes | `ROOM_404` | `2:00–3:00` | Hard silence cut → reflection → chosen boundary |
| **Epilogue** | Ending Card & Custom Stats | `Ending` | `0:30` | Respectful closure + persistent replay hooks |
| **Total** | Full run (with optional inspects & stamps) | **All 6** | **15–20 min** | Replay runs take ~6–10 min for alternate endings |

---

### Act I — Still Water & The First Door (`0:00–5:30`)

#### `APT_401` — Safe Hub
- Warm amber anchor (**Moth Jar**): restores `Spoons = 6`, lowers `Load -35` / `Strain -30`, clears active Shutdown drift, softens pending `EchoDebt`.
- Optional inspects: **Desk Note** (reminds controls & quiet evening date `9:14`), **Rain Window** (storm streaks reflect Nora's scarf), **Armchair / Blanket** (safe rest corner; triggers `BEHIND_GLASS` *choice* if Nora chooses to rest while in Shutdown).
- Gentle passive recovery: while standing in `401`, Load and Strain tick down quietly every `40` ticks and Spoons regenerate `1` per `240` ticks.

#### `HALL_4F` — Initial Loop (Stage 0 → Stage 1)
- Crooked, inverted copper-red **`404`** plate centered cleanly inside its door frame (no overhang, unmistakable `404` silhouette).
- Elevator permanently reads `4` on initial arrival; knocking politely on `404` repeats the corridor beat cleanly (*"You knock polite. Nothing answers."*).
- Bulletin board holds mundane landlord reminders (and later updates across Stages 1–3).
- Payphone sits silent beside the stairwell rail (`z=14`).

#### `APT_402` — Ms. Halvorsen (Multi-Beat Encounter)
1. **Beat 1 — Blank Guard**: Ms. Halvorsen stands mid-room (`z=42`) with a smooth blank face (`SPR_HALV_BLANK`). Standard polite pleasantries keep her guarded (*"Oh—nice rain tonight. Keeping busy?"*).
2. **Beat 2 — Double Empathy Reveal**: Choosing **`DIRECT_ASK`** (or **`SILENCE`** followed by **`DIRECT_ASK`**) breaks the script gently. Her portrait and sprite swap to `SPR_HALV_WARM` (glasses, lined warm eyes, gentle smile, amber cardigan pin). Lighting warms noticeably (`light(96)` pool) and the score shifts into open warmth.
3. **Beat 3 — Interactive Shortwave Radio Dial**: On the desk (`z=34`), after she trusts Nora (or via direct inspect once unlocked), Nora tunes **3 dial stops** (`LEFT/RIGHT` or repeated `[A]`):
   - `88.4`: Soft autumn storm static + distant foghorn (calm ambient texture).
   - `91.4`: Repeating muted time pip—hints that every clock on Floor 4 froze at `9:14` when the basement breaker slipped.
   - `104.0`: Faint resonant hollow knock repeating `TAP .. PAUSE .. TAP .. TAP`—foreshadowing `405`'s copper pipe!
4. **Beat 4 — Gift & Bridge**: Ms. Halvorsen hands over her handwritten index card (**`LITERAL_NOTE`** clue): *"404 isn't locked. Stop knocking polite. Listen to the pipe."* Unlocks the **`SHOW_NOTE`** non-verbal skill token (usable at full honesty even during Shutdown!).

---

### Act II — Friction, Rhythm & Escalation (`5:30–14:00`)

#### `APT_403` — Dinner Party (3 Core Interactables + Optional Inspects)
Brighter glare wash (`PAL_GLARE`, subtle `t <= 96`, capped `<= 32` in Calm Mode) and busier `crowd` pulse.

1. **Loud Host (Center Table, `x=82, z=30`)** — *Masking Debt pressure*:
   - **`SMALL_TALK`**: Clears the room's immediate expectation smoothly; pushes **1 entry** onto `EchoDebt[..6]` (+15 future strain, -1 Spoon when landing in `HALL_4F`).
   - **`POLITE_SMILE`**: De-escalates smoothly; pushes **2 entries** (or heavy echo) onto `EchoDebt` and raises slight immediate Mask Strain (+8).
   - **`DIRECT_ASK`**: Polite **bidirectional mismatch** (*"Oh—uh, I just meant how's the rain?"*). Zero blame, small awkward Strain bump (+8), zero debt.
   - **`STEP_BACK`**: Ask for breathing space; drops Sensory Load (`-15`), zero debt, leaves the evening open.
   - **`SILENCE`**: Valid pause; slows chatter momentarily and lets Nora notice the background clock ticking nowhere.
   - **`SHOW_NOTE`** *(if unlocked)*: Honest surprise (*"Oh—I hadn't realized it was loud in here."*). Permanently softens `403` glare (`g_party_softened = true`) and stops further passive Load spikes!
2. **Quiet Coat-Rack Guest (Left Alcove, `x=24, z=18`)** — *Double Empathy confidant*:
   - Hiding softly away from the table beside hanging coats. Choosing **`SMALL_TALK`** feels slightly draining to both of you; choosing **`SILENCE`**, **`STEP_BACK`**, or **`SHOW_NOTE`** brings a quiet smile of recognition (*"Too bright over there, huh?"*).
   - Lowers Load (`-12`), shares a tip about the hallway clock & breaker, and unlocks checking the **Coat Pocket** for hidden **Moth Stamp #1 (`STAMP_COAT_MOTH`)**.
3. **Frozen Wall Clock (`9:14`, `x=118, z=6`)**:
   - Inspecting behind or around the dining table (true 2.5D depth walk!) grants **`FROZEN_CLOCK`**: every clock on Floor 4 stopped together at `9:14`—yet the guests keep looping pleasantries as if time moved on.
4. **Optional inspects in `403`**:
   - **Dining Table Card**: Identical pre-written small-talk coasters (*"WEATHER / WEEKEND / COMMUTE"*).
   - **Punch Bowl**: Lukewarm citrus water smelling faintly of dust and orange peel.
   - **Steamed Window**: Fogged glass; outside rain moves in real time while inside stands still.

#### `LAUNDRY_405` — Laundry Room (Dryers + Pipe Rhythm Mini-Puzzle + Stamp + Fuse Box)
Humid slate lighting, gentle low-register bass pulse, zero sudden shrieks.

1. **Three Spinning Dryers (`z=24`)**: Desynced rotating drum lines; each dryer can be inspected for small sensory details (warm cedar towel scent, steady reassuring thump, single orphaned copper sock echoing Nora's scarf).
2. **Interactive `4-0-4` Copper Pipe Tap Rhythm Mini-Puzzle (`x=132, z=10`)**:
   - **Pattern (strictly aligned audio + visual)**: 120-tick loop pulsing at **`ph == 0` (`TAP`), `ph == 40` (`PAUSE` → `TAP`), `ph == 62` (`TAP`)** — clearly matching **`"TAP .. PAUSE .. TAP .. TAP."` (`4 - 0 - 4`)**.
   - **Phase 1 — Listen & Watch**: Amber concentric rings (`circb`) bloom around the riser pipe in exact sync with muted woody pipe knocks (`sfx_tap()`). **Works 100% visually** for muted/deaf/Calm Mode players (Calm Mode widens ring hold frames slightly and keeps ticks soft).
   - **Phase 2 — Tap Along (`[A]` interactive)**: Stepping up and pressing `[A]` opens a calm, zero-pressure 3-beat ring reticle right beside the pipe (`[·]   [·] [·]`).
     - Player presses `[A]` once for **Beat 1 (`4`)**, holds quiet across the **middle pause (`0`)**, presses `[A]` for **Beat 2**, and `[A]` for **Beat 3 (`4`)**.
     - Forgiving timing window (`±14` ticks; `±20` in Calm Mode). Missing a beat never harms Spoons or adds Strain—it emits a soft dull thud and lets you retry immediately!
     - Matching the rhythm sends a warm amber pulse up the riser pipe, grants **`PIPE_RHYTHM`**, unlocks the **`404` latch**, and updates `HALL_4F` to Stage 3!
3. **Lost-and-Found Box (`x=58, z=38`)**: Inspecting twice (or gently digging past a stray mitten) uncovers a pressed amber moth bookmark — hidden **Moth Stamp #2 (`STAMP_BOOKMARK`)**.
4. **Breaker / Fuse Box (`x=22, z=14`)**: Optional inspect connecting the story threads—switch `4F` tripped cleanly at **`9:14`**, humming in half-power standby since the storm rolled in.

#### `HALL_4F` — 4-Stage Hallway Loop Escalation

| Stage | Trigger | Elevator Digits | Overhead Lamps | Payphone (`z=14`) | Bulletin Board | Masking Debt Echo Strip |
|---|---|---|---|---|---|---|
| **Stage 0** | First entry | `4` (static) | 2 steady cold + 1 hum | Silent | Landlord notice + laundry hours | Empty |
| **Stage 1** | After `APT_402` or 1st `403` visit | `4.` (slow blink) | 2 cold + 1 warmer edge near `402` | Faint metallic chime on walk-by | New pinned scrap: *"CHECK 9:14"* | Active if `EchoDebt > 0` |
| **Stage 2** | After `403` Debt lands or `FROZEN_CLOCK` | `4..` (drifting) | 3 spaced pools (soft static dim in Calm) | **1 gentle ring** (answerable! Plays short static + honest echo line from `402` or Alter Ego) | Smudged index card: *"NOT LOCKED"* | Slim top-of-dock whisper strip (never hides prompt) |
| **Stage 3** | `PIPE_RHYTHM` tapped / `404` unlocked | `404` → `—` (steady) | **4th warm amber spill** pours under Door `404` | Calm warm dial tone (off-hook) | Small paper moth pinned beside `404` | Quiet / soft reflection only |

*Masking Debt Echo Strip discipline*: When returning to `HALL_4F` with queued `EchoDebt`, Nora pauses lightly as 1 short un-dithered thought whisper appears (*"did I smile too late?"*, *"sounded too flat?"*, *"should've stayed longer?"*), spending 1 Spoon and +18 Mask Strain (capped respectfully; triggers Shutdown if Spoons hit `0` or Load reaches `>= 95`). Never overlaps active dialogue boxes and clears smoothly when grounding (`B`) or visiting the Moth Jar.

---

### Act III — Walkable Stormy `404` Roof Landing (`14:00–20:00`)

**CRITICAL UPGRADE — NO auto-popup on entry!**
Unlike the early prototype that opened finale dialogue on frame 0 of `ROOM_404`, the upgraded `404` Roof Landing is a **playable, walkable atmospheric space**:

1. **Entry (`z=84`, just through the archway)**: Hard silence cut (`music_stop()`) gives way to soft rain hush and distant wind across open slate sky. The parapet guardrail cuts across the foreground (`z=86`). Nora's copper scarf billows gently in the storm breeze.
2. **Spatial Memory Echoes (walk left/right and deep through `z=64 → 48 → 32`)**: Three faint amber/glass floor markers shimmer softly along the wet roof tiles. Walking near or pressing `[A]` at each reflects **your actual choices**:
   - **Echo 1 — `APT_402`**: *Warm amber lantern* if Ms. Halvorsen was revealed (*"She lowered her voice and actually looked at me."*) vs *dim clock* if guarded (*"Two people speaking through thick doors."*).
   - **Echo 2 — `APT_403`**: *Small coat-rack pin* if you befriended the Coat-Rack Guest, *softened teacup* if you used `SHOW_NOTE` / `STEP_BACK`, or *cracked smile coaster* if you carried heavy Masking Debt.
   - **Echo 3 — `LAUNDRY_405`**: *Ringing copper pipe echo* if you tapped `4-0-4` (*"Tap. Pause. Tap. Tap. Something answered."*), noting `STAMP_BOOKMARK` or `Fuse Box` if discovered.
3. **Final Boundary — Alter Ego at the Mirror Arch (`x=80, z=22`)**: Nora walks up directly to face her Alter Ego across the wet tiles.
   - Un-dithered final choice reflects what Nora discovered (no hidden trick flags, clear honest labels):
     - **`HEAR & BOUNDARY`** *(when all 3 clues + Halvorsen trust)* → **`CLEAR_SIGNAL`** (gentle dawn wash spreads across the sky, warm amber moths drift out of the open archway, `cue_clear_signal()` plays!).
     - **`OPEN DOOR`** *(when Ms. Halvorsen trusted, `< 3` clues)* → **`HEARD`** (warm porch light shares quiet company).
     - **`WALK OUT`** *(polite scripts held / guarded)* → **`UNHEARD`** (calm rain exit; survived intact).
     - **`REST HERE`** *(available if arriving in Shutdown / Drift)* → **`BEHIND_GLASS`** (tucked warm rest behind safe glass; *also* accessible anytime in `APT_401` during Shutdown!).

---

### Bonus Depth: Optional Inspects, Hidden Moth Stamps & Dynamic NPC Reactions

#### Optional Environmental Inspects (Every Room)
| Room | Inspectable Props (in addition to core quest targets) |
|---|---|
| `APT_401` | Desk control postcard, Rain window, Potted fern, Armchair blanket (Shutdown rest trigger), Doormat |
| `HALL_4F` | Elevator button panel (`4`→`404`), Bulletin board (4 stages!), Payphone (ringing at Stage 2), Radiator hum, Bench (sit/breathe beat), Stairwell rail |
| `APT_402` | Wall of mismatched clocks, Shortwave radio dial (3 stations!), Armchair knit throw, Tea kettle (warm mug detail) |
| `APT_403` | Small-talk coasters on dining table, Lukewarm punch bowl, Fogged party window, Coat-rack pocket (**Stamp #1**) |
| `LAUNDRY_405` | All 3 spinning dryers (unique lines!), Fuse box (`9:14` breaker), Lost-and-found box (**Stamp #2**), Folding table stray sock |
| `ROOM_404` | Rain puddle reflection, 3 choice-reactive Memory Echoes, Open parapet skyline, Mirror pedestal |

#### Two Hidden Moth Stamps (`SAVE_STAMPS`, slot `4`)
1. **`STAMP_COAT_MOTH` (bit `0`, value `1`) — `APT_403` Coat-Rack Pocket**: Earned by speaking warmly with the **Coat-Rack Guest** (`SILENCE`, `STEP_BACK`, or `SHOW_NOTE`) and inspecting the hanging coat pocket beside them. A tiny brass moth pin pressed onto a quiet note: *"For people who count the exits."*
2. **`STAMP_BOOKMARK` (bit `1`, value `2`) — `LAUNDRY_405` Lost-and-Found Box**: Earned by inspecting the dusty lost-and-found box beside the dryers. A pressed paper moth bookmark folded around the number `404`: *"Kept my place."*

#### Dynamic NPC Post-Clue Reactions
| NPC | Before Clues | After `LITERAL_NOTE` | After `FROZEN_CLOCK` | After `PIPE_RHYTHM` | With Moth Stamps |
|---|---|---|---|---|---|
| **Ms. Halvorsen (`402`)** | Guarded blank small talk | Warm, relaxed; discusses radio dial | *"9:14? That's when the breaker sighed."* | *"You heard the pipe too? Go gently."* | Notices brass pin / bookmark fondly (*"Moths always find the quiet lamp."*) |
| **Host (`403`)** | Loud rehearsed chatter | Curious if `SHOW_NOTE` used (lowers glare!) | Bristles politely: *"Clocks? Oh, we don't watch those."* | Brief pause in chatter; slightly calmer | Unnoticed (subtle contrast!) |
| **Coat-Rack Guest (`403`)** | Quietly watches the exits | Relieved nod at `SHOW_NOTE` | *"Mine stopped at 9:14 too. Nice not to pretend."* | *"Heard a tapping through the wall. Felt steady."* | Warm quiet smile |
| **Alter Ego** | *"smile more"* / *"too loud"* | *"didn't need a script there?"* | *"every clock froze. why didn't we?"* | *"maybe it isn't locked after all."* | *"you kept a piece of quiet."* |

---

## 5. Core Mechanics & Respectful Representation Summary

### Social Skills Notebook (`SELECT`)
Two crisp, un-dithered tabs: **`SKILLS`** and **`CLUES`** (plus a compact bottom footer showing `STAMPS X/2` silhouettes). Every line fits **`24–28 chars × 2–3 rows`**.

| `SkillId` | Label | Effect | Trade-off |
|---|---|---|---|
| `SMALL_TALK` (`0`) | *Small Talk* | Smooth filler | Clears `403` quickly; **queues 1 `EchoDebt`** (-1 Spoon + Strain later in `4F`). |
| `POLITE_SMILE` (`1`) | *Polite Smile* | Rehearsed calm face | De-escalates host immediately; **queues `EchoDebt`** + immediate +8 Strain. |
| `DIRECT_ASK` (`2`) | *Direct Ask* | Blunt literal question | Mismatch in `403` (+8 Strain, zero debt); **unlocks Ms. Halvorsen in `402`**. |
| `STEP_BACK` (`3`) | *Step Back* | Ask for space | Lowers Load (`-15`), zero debt; valid with Coat-Rack Guest. |
| `SILENCE` (`4`) | *Silence* | Valid non-hostile pause | Calms room/pipe; **always usable in Shutdown**. |
| `SHOW_NOTE` (`5`) | *Show Note* | Unlocked in `402` | Hands over literal card; softens `403` permanently; **full honesty in Shutdown**. |

**Energy & states.**
- **Spoons (`0..6`, synced with `max_spoons() = 6`)**: 6 discrete copper pips in the top HUD.
- **Sensory Load (`0..100`)**: Driven by `403` glare and un-calmed `HALL_4F` fluorescent.
- **Mask Strain (`0..100`) + `EchoDebt[..6]`**: Polite wins in `403` bank delayed echoes that land quietly upon entering `HALL_4F`.
- **Shutdown / Drift**: Triggered when `Spoons == 0` OR `Load >= 100` OR `Strain >= 100`. Smooth cool-glass fade, dipped backlight (`>= 76`, `>= 88` in Calm), muffled music, calm-only verbs (`SILENCE`, `STEP_BACK`, `SHOW_NOTE`). **Never a game over.**
- **Stimming / Grounding (`B` hold)**: Nora pauses, gently sways in `SPR_HERO_GROUND`, swells an amber `light(92)` halo, softens tempo, and drains Load + Strain continuously. Works inside Shutdown!

---

## 6. Visual Style Guide (Synced with `room_404.ember`)

### 6.1 Exact 16-Slot `palette()` (`room_404.ember` Lines 407–410)

Hand-crafted **monochrome ink-and-paper noir + vivid copper-red scarf + warm amber moth glow**. Slots `0` (`INK`) and `7` (`PAPER`) form the locked **>14:1 high-contrast UI pair** (`#0b0d12` vs `#e8ebf0`).

```text
0b0d12:INK    141822:NIGHT  1f2533:DUSK   30394b:SLATE
49556c:STEEL  6d7a92:FOG    9ea8b8:MIST   e8ebf0:PAPER
2a171c:OXBLD  6e2329:RUST   c84437*1:SCARF e87a4a*2:EMBER
f4b24e*4:AMBER ffe399*5:MOTH 3b5169:GLASS 789bb8:DRIFT
```

| Slot | Const | Hex | Glow | Primary Role |
|---:|---|---|:---:|---|
| 0 | `C_INK` | `#0b0d12` | `*0` | Locked UI background, deep outlines, void, door recess |
| 1 | `C_NIGHT` | `#141822` | `*0` | Back walls, dialogue card base, deep floor edge |
| 2 | `C_DUSK` | `#1f2533` | `*0` | Mid-dark wall, far floor, coat silhouettes |
| 3 | `C_SLATE` | `#30394b` | `*0` | Mid floor, doors, furniture shadow |
| 4 | `C_STEEL` | `#49556c` | `*0` | Railings, window mullions, dryer trim, pipes |
| 5 | `C_FOG` | `#6d7a92` | `*0` | Secondary UI labels, **blank smooth faces**, distant haze |
| 6 | `C_MIST` | `#9ea8b8` | `*0` | Lit plaster, bright wall edges, cool highlights |
| 7 | `C_PAPER` | `#e8ebf0` | `*0` | **Locked primary UI text**, warm eyes/features, paper cards |
| 8 | `C_OXBLOOD` | `#2a171c` | `*0` | Scarf deep shadow, dark warm wood, grounding edge tint |
| 9 | `C_RUST` | `#6e2329` | `*0` | Scarf shade, copper pipe shadow, brick accent |
| 10 | `C_SCARF` | `#c84437` | `*1` | **Nora's vivid copper-red scarf** & `404` plate |
| 11 | `C_EMBER` | `#e87a4a` | `*2` | Warm copper rim light, pipe highlight, active accents |
| 12 | `C_AMBER` | `#f4b24e` | `*4` | **Moth Jar glow**, Halvorsen reveal warmth, `CLEAR_SIGNAL` |
| 13 | `C_MOTH` | `#ffe399` | `*5` | Bright moth wings, lamp core, dawn break highlight |
| 14 | `C_GLASS` | `#3b5169` | `*0` | Storm rain tint, Shutdown "behind glass" wash |
| 15 | `C_DRIFT` | `#789bb8` | `*0` | Alter Ego edge rim, cool window highlight |

### 6.2 `palette_fade()` State Targets (`t` in `0..256`)

- **`PAL_SHUTDOWN`** (synced with `room_404.ember:415-420`, cool low-contrast glass):
  ```text
  0e131a 1a222d 283240 384454
  4b5869 657385 8895a6 b8c2cf
  232028 453238 6e4648 8c5c52
  9e8660 b8a682 32495e 66829b
  ```
- **`PAL_CLEAR`** (synced with `room_404.ember:424-429`, amber dawn break):
  ```text
  100e14 1d1924 2d2834 423c4a
  5e5664 857d8a b8b0b4 f7f1e6
  3a1b1d 7c292b c84437*1 ec844a*3
  f8bd54*5 ffea9e*6 4b5b73 8aa4bd
  ```
- **`PAL_GLARE`** (subtle `403` cool highlight lift, `t <= 80` standard, `<= 24` Calm Mode):
  ```text
  0b0d12 181d28 283040 3d4759
  5b6880 8491a6 b8c2d0 f0f2f4
  2a171c 6e2329 c84437*1 e87a4a*2
  f4b24e*3 ffe8a8*4 4e667e 94b4cc
  ```
- **Door Fade (`PAL_BLACK`)**: Smooth 14-frame dip toward `0b0d12` (`#0b0d12` all slots) — zero harsh white flashes.

### 6.3 `24×24` Expressive Portraits (Sprite Bank IDs `16..27`)

Ember Pocket natively supports `1..32` px sprites across IDs `0..63`. Existing world sprites occupy `0..15`; portraits occupy `16..27`, placed cleanly via either (a) a crisp `26×26` framed left inset inside the dialogue box (`x=8..31, y=109..132`, text at `x=36`, ~`19 chars × 3 rows`) or (b) a framed portrait perched cleanly above-left of the dialogue box (`x=6..33, y=72..99`, preserving full `~24 chars × 3 rows`). Define portrait sprites in a separate `load_portraits()` function to stay comfortably below Ember Pocket's 32 KB string-literal cap per function.

**Signature visual motif — blank smooth faces → warm human features:**
- **ID `16` — `SPR_PORT_NORA_CALM`**: Symmetrical bob hair, calm open eyes, vivid copper scarf collar (`C_SCARF`/`C_EMBER`).
- **ID `17` — `SPR_PORT_NORA_GROUND`**: Soft closed eyes, tucked chin, gentle amber rim dots along scarf (`C_AMBER`).
- **ID `18` — `SPR_PORT_NORA_TIRED`**: Slightly hooded lids, cool `C_GLASS` side rim, muted scarf shade (Shutdown / heavy debt—never scary or distressed caricature!).
- **ID `19` — `SPR_PORT_HALV_BLANK`**: Neat silver cardigan collar, **smooth featureless `C_FOG`/`C_MIST` oval face** (polite fog).
- **ID `20` — `SPR_PORT_HALV_WARM`**: **Revealed warm human face!** Fine wire glasses (`C_STEEL`/`C_PAPER`), gentle crow's-feet smile, warm `C_AMBER` cardigan pin, soft amber cheek bounce.
- **ID `21` — `SPR_PORT_HOST_BLANK`**: Crisp blazer & tie, smooth blank grin-less oval under cool `C_MIST` top glare.
- **ID `22` — `SPR_PORT_HOST_SOFT`**: After `SHOW_NOTE`—eyebrows lift slightly, honest surprised eyes snap into mild focus (less scary, just another human caught in a loop!).
- **ID `23` — `SPR_PORT_GUEST_SHY`**: Raised turtleneck, tucked shoulders, soft blank-ish oval with faint downward shadow.
- **ID `24` — `SPR_PORT_GUEST_WARM`**: Quiet relieving eyes, subtle crooked smile peeking above turtleneck collar, tiny brass dot edge.
- **ID `25` — `SPR_PORT_EGO_VEIL`**: Cool `C_NIGHT`/`C_DRIFT` silhouette, distant single-pixel reflective eyes behind mist.
- **ID `26` — `SPR_PORT_EGO_OPEN`**: In `ROOM_404` (`CLEAR_SIGNAL`/`HEARD`), gentle human outline mirroring Nora's scarf angle—no longer ominous, just tired protection letting its shoulders drop.
- **ID `27` — `SPR_PORT_NOTE_ICON`**: Warm index card (`C_PAPER` + `C_AMBER` wax moth dot) for `LITERAL_NOTE` / `FROZEN_CLOCK` / `PIPE_RHYTHM` readouts.

*(Stamp icon sprites `28 = STAMP_COAT_MOTH`, `29 = STAMP_BOOKMARK` — `10×10` crisp badges for Notebook & Epilogue.)*

### 6.4 Ambient Atmosphere, Motion & Transitions

- **Autumn rain**: Slanted 2-layer `C_GLASS`/`C_DRIFT` streaks outside windows (`APT_401`, `APT_402`, `APT_403`, `ROOM_404`) plus quiet splash ticks along roof rail (`ROOM_404`). Static/slower sparse streaks in Calm Mode.
- **Interior dust motes**: 6–8 slow floating 1px `C_MIST`/`C_MOTH` motes drifting diagonally across warm light cones (`401` Moth Jar, `402` revealed lamp, `404` dawn).
- **Laundry steam wisps**: Soft rising 1–2px `C_MIST` tufts above `405`'s 3 spinning dryers (reduced cadence in Calm Mode).
- **Moths (`SPR_MOTH_A/B`)**: Gentle orbital wobble inside `401`'s jar (`light(100)`); drift free across `ROOM_404` during `CLEAR_SIGNAL` dawn!
- **Flowing copper-red scarf walk cycle**: During `SPR_HERO_WALK_A/B`, draw a 2–3 segment dynamic **scarf tail** (`C_SCARF` / `C_RUST` / `C_EMBER` tip) trailing 1–3px opposite Nora's facing/velocity (and fluttering gently sideways in `ROOM_404`'s roof wind!).
- **Doorway open / step-in transitions** (16–18 frames):
  1. Frames `0..5`: Door leaf slides/swings inward showing dark stairwell/amber light spill.
  2. Frames `6..11`: Nora walks 2px into `z=0` recess and trims height by 2px behind the jamb clip.
  3. Frames `12..17`: Smooth dip toward `C_INK` (`PAL_BLACK`), room swaps, reverse open fade at destination `z=22`.
- **Subtle depth cues**: Converging perspective floor boards, contact shadow ovals under every actor/prop scaled by `z`, darker back walls vs brighter foreground baseboards, faint foreground railing slats (`z=82..86`) occluding Nora's boots naturally.

### 6.5 Loop-Free `@shader room_mood` & Un-Dithered `light(100)` UI Rules

- **Strict shader discipline** (GLSL ES 3.00 transpiler-safe, zero loops, zero mutations):
  - Runs **after** Pass 2 (world + actors), **before** Pass 4 (UI).
  - Never touches top HUD strip (`y < 14`), **never touches scarf/amber/moth slots (`c` in `10..13`)**, and uses clean 2×2 Bayer ordered ink dithering only in shadow/vignette margins.
  - High Sensory Load (`sh_load > 0.25 && sh_calm < 0.5`): gentle horizontal fluorescent banding (`sin(y * 0.55 + sh_time * 3.1)`), completely OFF in Calm Mode.
  - High Mask Strain: soft radial vignette (narrowed tunnel vigilance), relaxed to `0.06` during `CLEAR_SIGNAL`.
  - Shutdown: cool `C_GLASS` edge wash while keeping focal halo readable.
- **Un-dithered high-contrast UI contract**:
  - Reset `zmode(0)` and `light(100)` immediately before drawing **HUD bar, `[A]` prompts, retiring badges, dialogue box, `24×24` portraits, choices, Notebook (`SELECT`), Pause (`START`), Title, and Ending cards**.
  - Background `C_INK` (`#0b0d12`) or `C_NIGHT` (`#141822`), crisp 1px border `C_STEEL`/`C_PAPER`, text `C_PAPER` (`#e8ebf0`). Active highlight chip uses `C_SCARF` or `C_AMBER` with high-contrast label—**never dithered or blurred**.

---

## 7. Audio, Speaker Voice-Blips, Shutdown Flow & 4 Endings

### 7.1 Per-Room Dynamic `music()` Feel (Synced with `room_404.ember`)

Base score: `tune room404` with three seamless sections (`main`, `crowd`, `safe`) plus `cue_clear_signal()`:

| Room / State | Section | Tempo (`tps`) | Key / Mode | Lane Mix (`lead/bass/arp/drums`) | Calm / Shutdown Modulation |
|---|---|---|---|---|---|
| **Title** | `main` | `11` | `A minor (5)` | `10 / 8 / 0 / 0` | Volume `9` in Calm (`13` std) |
| `APT_401` | `safe` | `12` | `A major (0)` | `10 / 9 / 5 / 0` | Soft warm chord blanket; steady pulse |
| `HALL_4F` | `main` | `10` | `minor (5)` → `phrygian (2)` if `strain > 45` | `9 / 10 / 4 / 3` | Calm softens drums & upper cutoff (`music_filter(-1, 2400, 1)`) |
| `APT_402` (blank) | `main` | `10` | `A minor (5)` | `9 / 10 / 4 / 3` | Quiet ticking clock feel |
| `APT_402` (warm!) | `safe` | `12` | `A major (0)` | `10 / 10 / 5 / 0` | Warm transition cue (`sfx_clue()`) |
| `APT_403` | `crowd` | `8` (`7` if `load > 60`) | `A phrygian (2)` | `8 / 10 / 7 / 8` | **Calm**: `tps=10`, `5/10/2/3`, soft low-pass (`cut=1800`) |
| `LAUNDRY_405` | `crowd` | `10` | `A dorian/phrygian` | `4 / 11 / 2 / 6` | Bass-forward gentle dryer thrum so `4-0-4` taps read clearly |
| `ROOM_404` (entry) | `music_stop()` | — | — | Hard silence cut | Storm rain hush + low wind breath only |
| **Grounding (`B` hold)** | active | `11` (`12` Calm) | current | `7 / 13 / 0 / 0` | Drops upper bus, foregrounds steady calming bass pulse |
| **Shutdown / Drift** | active | `14` | current | `3 / 10 / 0 / 0` | `music_filter(-1, 950, 2)` "thick glass" gentle muffle |
| **`HEARD` / `CLEAR_SIGNAL`** | `safe` + `cue_clear_signal` | `12` | `B major (+2)` | `11 / 11 / 6 / 0` | Open amber cadence; never loud or piercing |

*(Note: `music_filter(lane, cut, res)` is supported directly on Ember Pocket; `lane = -1` clamps all melodic lanes cleanly without touching SFX.)*

### 7.2 Speaker Voice-Blip Pitch Table

Short, gentle `voice()` + `tone()` character blips triggered every 3rd–4th printed glyph during typewriter reveal (skipped/softened when `g_muted`, damped in Calm Mode):

| Speaker ID | Character | Waveform / Voice | Base Pitch → End (Hz) | Duration (ms) | Feel |
|---:|---|---|---:|---:|---|
| `0` | Narrator | `triangle` (soft) | `220 → 205` | `18` | Quiet paper hush |
| `1` | Nora | `triangle` | `310 → 335` | `20` | Warm grounded breath |
| `2` | Ms. Halvorsen (blank) | `triangle` | `265 → 250` | `20` | Distant polite fog |
| `2b` | Ms. Halvorsen (warm) | `triangle` (gentle) | `290 → 320` | `24` | Open human clarity |
| `3` | Host (`403`) | `pulse` (muted vol) | `380 → 355` | `16` | Brisk rehearsed cadence |
| `4` | Coat-Rack Guest (`403`) | `sine` / soft `triangle` | `240 → 260` | `22` | Shy, unhurried hush |
| `5` | Alter Ego | `triangle` (low) | `175 → 160` | `26` | Tired soft echo |
| `6` | Clues / Note Card | chime `triangle` | `440 → 495` | `28` | Crisp paper flick |
| — | Pipe Tap (`4-0-4`) | resonant low knock | `294` (`beep`, `30ms`) | `30` | Hollow copper tap |

*(Calm Mode caps max voice volume lower and drops pulse duty sharpness.)*

### 7.3 Playable Shutdown / Drift Flow

```text
  [Normal Play]
        |  (Spoons == 0  OR  Load >= 100  OR  Strain >= 100)
        v
  [Shutdown / Drift — Protective Pause Behind Glass]
    • Palette smoothly mixes toward PAL_SHUTDOWN (t -> 200)
    • backlight() gently dips to 76 (kept >= 88 in Calm Mode)
    • music_filter(-1, 950, 2) + tempo 14 + bass heartbeat
    • Dialogue verbs narrow cleanly to: SILENCE / STEP_BACK / SHOW_NOTE
    • Movement remains playable (never locked, never game over!)
        |
        +---(Hold B ~1.5s anywhere)----------> Vents Load/Strain, steadies breath
        |                                       (can leave Shutdown once Load<80, Strain<80 & Spoons>0)
        |
        +---(Walk to 401 Moth Jar, press A)--> Full recovery: Spoons=6, Load-35, Strain-30,
        |                                       clears Shutdown, pops soft amber reset chime
        |
        +---(Walk to 401 Armchair / Bed, press A) OR (Choose "REST HERE" at 404)
                                             --> Valid ending: BEHIND GLASS (Bit 1)
```

### 7.4 Four Respectful Endings & Custom Epilogue Stats

All four endings unlock persistently in `save(0)` as a 4-bit bitmask. None shame the player or present conformity as "winning."

| `EndingId` | Bit | Title | Trigger | Scene Visual & Audio | Closing Theme |
|---:|---:|---|---|---|---|
| `0` | `1` | **`UNHEARD`** | Exit `404` / stairwell after holding polite scripts without opening up | Cool rain archway, solitary copper scarf, sparse `main` cadence (`tps=14`). | You survived the night intact, just unseen. |
| `1` | `2` | **`BEHIND GLASS`** | Choose to rest at `401`'s Moth Jar / Armchair while in Shutdown (or `REST HERE` at `404`) | Soft amber glass halo wrapped around sleeping room, slow comforting bass pulse. | Rest is valid. Tomorrow has more room. |
| `2` | `4` | **`HEARD`** | Earned Ms. Halvorsen's trust (`DIRECT_ASK` / `SHOW_NOTE`) and resolved `404` without all 3 clues | Warm lit landing, Alter Ego shoulders relax, open `safe` major motif. | Someone listened without demanding a script. |
| `3` | `8` | **`CLEAR SIGNAL`** | All 3 clues (`LITERAL_NOTE`, `FROZEN_CLOCK`, `PIPE_RHYTHM`) + Halvorsen trust + honest boundary at `404` | `PAL_CLEAR` amber dawn wash, free moths drifting skyward, `cue_clear_signal()`. | Boundaries named, warmth kept, storm breaking. |

**Custom Epilogue Card (un-dithered `light(100)` over calm dimmed scene):**
- Header: `ENDING: <TITLE>`
- Compact 2-column stat strip (strictly warm, descriptive—**zero letter grades, zero shame**):
  - `ENDINGS   X/4` (persistent from `save(0)`)
  - `CLUES     X/3` (run count; records best in `save(5)`)
  - `STAMPS    X/2` (with tiny earned stamp icons! persistent from `save(4)`)
  - `RESTED    X` (times grounded with `B` or rested at Moth Jar)
  - `RUNS      N` (from `save(2)`) + subtle `CALM` pip if Calm Mode was active.
- Bottom prompt: `[A] PLAY AGAIN   [START] TITLE`.

---

## 8. Save Slot Contract (`0..5` of `kSaveSlots = 64`)

Signed `i32` slots persisted per cart via `save(slot, val)` / `load(slot)`. Slots `0..3` remain **100% backward compatible** with the existing prototype; slots `4..5` are purely additive and default to `0` on cold start.

| Slot | Constant | Type / Range | Meaning |
|---:|---|---|---|
| `0` | `SAVE_ENDINGS` | 4-bit mask (`0..15`) | Discovered endings bitmask: `1=UNHEARD`, `2=BEHIND_GLASS`, `4=HEARD`, `8=CLEAR_SIGNAL` |
| `1` | `SAVE_CALM` | bool (`0`/`1`) | Calm / Sensory-Safe Mode preference (persisted across boots & restarts) |
| `2` | `SAVE_COUNT` | counter (`>= 0`) | Total completed runs / endings reached |
| `3` | `SAVE_LAST_END` | enum (`0..4`) | Most recent ending id (`1..4`, `0` if none yet) |
| `4` | `SAVE_STAMPS` | 2-bit mask (`0..3`) | Hidden Moth Stamps bitmask: `1=STAMP_COAT_MOTH`, `2=STAMP_BOOKMARK` |
| `5` | `SAVE_BEST_CLUES` | count (`0..3`) | Best unique clues discovered in a single run (`max(prev, run_clues)`) |

---

## 9. Implementation Hand-Off Contract (`@r404-dev`)

- **Files allowed**: `docs/planning/plan_ROOM_404.md` and `console/examples/games/room_404.ember` only.
- **Exact identifiers preserved**:
  - Rooms: `R401` (`APT_401`), `Hall` (`HALL_4F`), `R402` (`APT_402`), `R403` (`APT_403`), `R405` (`LAUNDRY_405`), `R404` (`ROOM_404`).
  - Skills: `SmallTalk`, `PoliteSmile`, `DirectAsk`, `StepBack`, `Silence`, `ShowNote`.
  - Clues: `LiteralNote` (`LITERAL_NOTE`), `FrozenClock` (`FROZEN_CLOCK`), `PipeRhythm` (`PIPE_RHYTHM`).
  - Endings: `Unheard`, `BehindGlass`, `Heard`, `ClearSignal`.
  - Save slots: `SAVE_ENDINGS=0`, `SAVE_CALM=1`, `SAVE_COUNT=2`, `SAVE_LAST_END=3`, `SAVE_STAMPS=4`, `SAVE_BEST_CLUES=5`.
- **Sprite bank reservation (`0..63`)**:
  - `0..15`: existing world/actor/prop sprites (keep IDs intact!).
  - `16..27`: `24×24` expressive portraits (`SPR_PORT_*`, blank ovals → warm features).
  - `28..29`: `10×10` Moth Stamp badges (`STAMP_COAT_MOTH`, `STAMP_BOOKMARK`).
- **Key upgrade targets over v1 prototype**:
  1. Remove auto-popup on entering `ROOM_404` (`enter_room_now()`) — make the stormy roof landing walkable with 3 choice-reactive Memory Echoes before meeting the Alter Ego at `z=22`, add a return arch/threshold back to `HALL_4F`, and **re-call `tune_room404()` when leaving `g_music_state == 6`** after `music_stop()`.
  2. Add diegetic first-90s onboarding (retiring `[HOLD B]` badge only when `load >= 35` or Shutdown, single-blink `[SEL]` badge, 3-beat inhale/hold/exhale grounding pulse on `B` hold).
  3. Add interactive `4-0-4` copper pipe tap rhythm mini-puzzle in `LAUNDRY_405` (synced strictly to `ph == 0 || ph == 40 || ph == 62`).
  4. Expand `APT_402` (3-station shortwave radio dial) + `APT_403` (Coat-Rack Guest confidant + optional inspects; bump `DrawItem[8]` → `DrawItem[12]` or `[16]`) + `HALL_4F` (4-stage escalation: elevator digits, lamps, ringing payphone, board, debt echo strip).
  5. Add `24×24` expressive portraits in `load_portraits()` (staying under 32 KB/fn), speaker voice-blip pitches, fixed 1× sprites with flowing scarf tail ribbon + shadow scaling, doorway open/step-in animation, 2 hidden Moth Stamps (tracked separately in `g_stamps` bitmask so `g_clues` `X/3` stays clean), and custom epilogue stats card.
  6. Fix `use_moth_jar()` Shutdown flow so `after == 4` presents a real 2-option choice (`Rest behind glass` vs `Keep exploring`) rather than unconditionally triggering `BEHIND_GLASS`.
  7. Update `save()`/`load()` to slots `0..5` (`SAVE_STAMPS=4`, `SAVE_BEST_CLUES=5`).
  8. Activate `g_dlg_page` with static string-literal dispatch per `(g_dlg_id, g_dlg_page)` for multi-beat dialogue (no dynamic string slicing).
- **Runtime & quality gates**:
  - Zero traps, zero `music:`/`palette:`/`sprite:`/`shader` log errors on **both** `--backend jit` and `--backend interp` (bit-exact parity).
  - Tick cost comfortably under `2,000,000` units (target `< 120,000` units p99).
  - Zero external assets, zero dynamic string allocations, zero external game/franchise references anywhere in cart or docs.
  - Visually verify 4× PNG dumps covering: Title (`CALM` toggle), `APT_401` Moth Jar + onboarding, `HALL_4F` depth sorting & Stages 0/3 (`404` plate crisp!), `APT_402` blank→warm `24×24` portrait + radio dial, `APT_403` Host + Coat-Rack Guest + Stamp #1, `LAUNDRY_405` `4-0-4` pipe mini-puzzle + Stamp #2, `ROOM_404` walkable echoes (no auto-popup!), Shutdown / `BEHIND GLASS`, and `CLEAR SIGNAL` epilogue stats card.

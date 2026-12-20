# Research: modern generation techniques for `vary` piano rolls

Status: research report, 2026-12-20. Brief: `docs/ROADMAP.md`, section "Procedural Music: Modern Generation
Techniques for `vary`". The code change waits until Romi's Castle merges (ROADMAP item 7). Nothing here changes
the tune syntax or any native.

How this report was made. Three research passes surveyed the field: machine learning on symbolic music
(2023-2026), algorithmic composition, and game and adaptive music. A fourth pass mapped the current code. This
report merges them. Where they disagreed, the code map wins, because it was read from the source. I checked the
claims this report depends on against the checkout at `docs/musicgen-scoreboard-todos`. These were
`vary_generate_bar_sec`, `mu_refresh_vary`, `vary_gen`, `n_music_vary`, the muted-copy tests and Last Ember's
music driver. Every weight, band, threshold and K below is an **untuned starting value** for the listening
review, not a fitted number.

**Revision (2026-12-20, after review).** The walk, the repair mode, the score, the level formula and the drum
ranking were redesigned (see the Review log at the end). The numbers quoted for them come from **my own Python
reimplementation of the pseudo-code in section 5**, run from stdin against the real `VaryRng` and
`vary_mix_seed` (copied from `console_music.inc` lines 57-90). They are not from the project code. The corpus
is the lead rows of the 6 shipped scramble sections plus Last Ember `title`, `storm` and `tempest`: 48 written
bars, gens 1..64, 3,072 bar-gens per level. "Leaps" means intervals of 3 or more scale degrees.

**Revision 2 (2026-12-20, after the second review, E1-E12).** The scramble walk, the motif repair, the drum
endings and ranking, the ending gate, drift's wrap, the tier-4 driver and the Last Ember `title` rules changed
again (Review log, E rows). Every number in sections 5, 6, 7 and 8 that describes the new designs comes from a
**second reimplementation**. It is Python run from stdin with the real `VaryRng` and `vary_mix_seed`, plus the
reviewer's tune loader (`rev2/walk.py`, imported read-only). It is not project code, and nothing was run in the
checkout. The corpora are these:
- **Scramble.** The lead rows of the 6 shipped scramble sections: 32 bars, gens 1..64, at each level L1-L3.
- **Check 9 and fix-up counters.** All 305 shipped lead bars with 2 or more onsets.
- **Motif.** The 16 motif lead sections of the bundled carts: 104 bars, 389 on-beat onsets, 171 of them written
  non-chord tones.
- **Drums.** The 172 drum bars under a `fill` rule in the bundled carts.

These reproduce the reviewer's baselines: 83% of fill bars have a snare on step 12, the written mean is 2.66
hits on steps 12-15, and today's scramble moves 83% of beat notes. The Music tool numbers come from the real
`web/console/music_kit.js` run under node 20. Where a number still describes the first revision's design, the
text says so.

Line numbers refer to `console/core/console_music.inc` unless another file is named.

---------------------------------------------------------------------------------------------------------------------

## 1. Summary

Today each varied bar is an independent random edit of one written bar. Nothing plans across bars. The edits
ignore melodic shape. The drum fills come from 4 stock endings. In Last Ember every lane varies on the same bars,
in lockstep. These six changes fix that and keep the API as it is:

1. **Phrase-aware context for every mode.** Pass the bar's position inside its vary window into the generator.
   Give each window a plan: statement, answer, cadence (a 1-bar window is a "single", not a cadence). The bars
   of one window share one "treatment", so the same operation is applied to successive written bars, which
   sounds like a sequence rather than noise. In `motif` the treatment is the operator and its parameters. In
   `scramble` it is whether the window uses SHIFT, and which weaker beat may move at L1. A shuffle bag stops the same operator from being picked twice in a
   row across windows. An intensity level L (0..3) comes from a ruler over `gen` (0,1,0,2,0,1,0,3) **plus** a
   graded coverage term (0, 1 or 2, from the share of the cycle the rule varies; `for 0` counts as full
   coverage). Section 5.1 tabulates L for every shipped rule shape. *Why it is audible:* varied bars start to
   form phrases that resolve before the written bar returns, and depth has a rhythm across the minutes of a tune.
2. **A constrained re-pitching walk for `scramble`, with the level as a real lever.**
   - **What it keeps.** The written rhythm, and the downbeat and mid-bar notes (steps 0 and 8) at their written
     pitch (except on the rare bars where nothing else can change; 5.2 counts them). It regenerates the other pitches.
   - **What the level opens.** At L1 one weaker beat, step 4 or 12, chosen once per window, may move to a chord
     tone within 2 degrees. At L2-L3 both may. L3 widens the leap limit by one degree.
   - **SHIFT.** Half of the L3 windows swap the bar's halves (SHIFT, the bounded form of today's cell
     permutation) and repitch the swapped bar at L1 strength.
   - **How the rules are encoded.** Hard rules are **bit masks**. Soft preferences are `1 << e` weights.
   - **Measured on the 6 scramble sections** (my reimplementation). The share of notes that change is 38%, 54%
     and 64% at L1, L2 and L3 (REPITCH). Beat notes moved: 13%, 30% and 39%. Leaps per bar are 0.74, 0.75 and
     1.35, against 0.78 written. Between gen and gen+1 the same bar repeats exactly 5.8%, 4.8% and 1.1% of the
     time (L3 includes SHIFT).
   - **Today's scramble** changes 76% of notes and moves 83% of beat notes, with 2.70 leaps per bar. The first
     revision's walk changed 29-38% of notes and moved no beat notes.

   *Why:* "same tune, different notes", with depth that follows L in counts a listener can check (rubric
   question 1), a seam into the next written bar, and a shared treatment per window. `motif` no longer uses the
   walk. Its transforms are kept exactly, except for one deterministic chord rule on steps 0 and 8 (5.3).
3. **Integer scores as property tests, not as a best-of-3 selector on the console.** I measured best-of-3 with
   two different scores on the first revision's walk (section 5.2). It removes only about 0.2 leaps and 0.2-0.4
   contour breaks per bar, and it pulls the output toward the written bar, for 3 times the cost. So the console
   generator draws once. The score functions become the CI checks, and best-of-K stays in the authoring-time
   Music tool (section 7).
4. **Drums from ranked additions and level-graded endings written on top of the written bar**, in place of
   `fill`'s 4 fixed endings.
   - **Additions.** They go to offbeats and sixteenths, never stack on an occupied beat, and never add a kick or
     snare on steps 0, 4, 8 or 12. Three hand-written priority tables rotate every 4 generations, so the first
     added hit varies. Today's single-table design puts a snare on step 15 first in 83% of bars. With the three
     tables that share is 28%, and a bar sees 5.2 different first hits over 32 gens instead of 1.6.
   - **Endings.** They are ORed onto steps 12-15 (4 families times 3 levels), so the written backbeat and every
     written hit stay. Across all 172 fill bars, every family and level, a written hit is removed in 0 of
     11,008 cases. The mean is 4.2, 5.0 and 5.5 hits on steps 12-15 at levels 1-3, against 2.66 written (today's
     endings: 4.0, the second reviewer's count, not re-measured).
   - **Gate.** The full ending plays at a phrase end, which for an 8-bar loop means bar 3 or 7. Other window ends
     add a 2-step pickup on top of the written steps.

   *Why:* fills stop recycling, they never open holes, and the composer's own turnaround is always heard,
   embellished.
5. **Typed ornaments and targeted fills.** Added lead notes are chosen as a type first: passing tone, neighbour,
   anticipation of the next downbeat, or escape tone. Then the pitch that realises the type is chosen. Lead fills
   aim at the next bar's first note. `drift` gets a density cap, a pull toward the middle of the range, cell
   rotation, and a continuous wrap. Today the replay jumps from 32 mutations back to 1 at gen 33; the new wrap
   plays the replay back down from 32 (ping-pong), so neighbouring generations always differ by one mutation.
   *Why:* ornaments sound like idiom rather than random neighbours, and long drifts neither creep to the edge of
   the range nor snap back.
6. **Last Ember: tune text and a cart driver that covers the whole run, with no engine change.**
   - Give each lane a vary cycle whose length shares no factor with the others' (pairwise coprime cycles), in
     `title`, `play`, `storm` and `tempest`.
   - Fill the silent `play` arp lane and fade it in with speed (5 real volume steps).
   - Raise coverage, and with it L, in bands through `music_vary`: by speed and distance in `play`, by tier in
     the storm.
   - At tier 4 (60,000 points, where a long run is spent), the driver works in bands of 32 bars (about 43 s).
     Each band starts with a short relax valley, and the key rotates through +2, +4 and +5 semitones with
     `music_transpose`, so the written lead returns in 3 keys. After 6 bands (about 4.3 minutes) one escalation
     step raises the lead and drum coverage.
   - A **second written section**, `surge`, with its own chords (`0361`) and its own rhythm, is recommended. It
     alternates with `tempest` and is varied by `motif`, not by `scramble`. It is drafted in 6.2 for the
     listening review.
   - Add vary rules to `tempest`, which today repeats its lead unchanged. Its scramble rule and the tier-4
     scramble override never ship before the new scramble (stage S2); in the recommended order (9) all Last
     Ember text and the driver land after S2-S4.

   *Why:* the run builds audibly from the first second, and the tier-4 phase changes key, density and (with
   `surge`) harmony on a schedule a listener can hear. Rotating the vary seed per band is **not** a source of new
   material. A bar's set of possible outputs does not depend on the seed, so a new seed only redraws from the
   same set. Section 6.2 states what a player hears in a 3-minute `play` phase and in 10 minutes at tier 4, with
   and without `surge`.

Items 1-5 change the generator in the C++ core and its JS twin together. Item 6 needs no engine change, but it
still rebuilds the web modules (the bundled `console/carts/*.ember` are module inputs), so it also waits for
Romi's Castle (section 9).

---------------------------------------------------------------------------------------------------------------------

## 2. The system today

Sources: the code map, checked against the checkout.

**Where it runs.** `mu_step` calls `mu_refresh_vary(m, sv, b, bar_idx)` (line 589) on the first step of each
bar. This happens inside `ec_tick`, after the cart's `@on_tick`. For each lane:

```
gen = vary_gen(rule, bar_idx)
if gen > 0 and the lane has a row:
    vary_generate_bar_sec(sv, mode, rule, lane, b, gen, out[16])   (line 171)
```

The function is pure. Its inputs are the written section `sv` (all four lanes, the chords, the mode), the rule,
the lane, the loop bar `b` (0..7) and `gen`. It never sees `bar_idx`, earlier output or game state. The RNG
(`VaryRng`, line 57) is a Weyl step plus the murmur3 finalizer. It is seeded per call by
`vary_mix_seed(seed, lane, gen, bar)`.

The generator re-runs mid-bar, for the same bar, after any of these:
- `music_vary`
- `music_transpose`
- a section switch
- a same-name `music()` with new content

The re-run must give the same bar. That is one reason stored state is out: any memory must be recomputed from
the inputs.

**`gen`.**
- With `for Y`, the cycle is `X+Y` bars. Bars `0..X-1` of each cycle are written. The last Y bars share
  `gen = bar_idx/(X+Y) + 1`.
- With `for 0`, `gen = bar_idx / X`.
- `bar_idx` (`bar_count`) does not reset on a section switch. It resets on a new tune name, a queued tune and
  `music_stop`.

**The five modes** (lines 186-546). There are 16 steps per lane-bar.

| Mode | Lead | Bass | Arp | Drums |
|---|---|---|---|---|
| 0 scramble | With one onset: move it ±2/4/7 scale steps and snap it to the chord. Otherwise, 50%: Fisher-Yates shuffle of the pitches over the same rhythm. 50%: permute the four 4-step cells. Strong beats snap to the chord. | shuffle the letters over the onsets | swap rate codes, maybe a cut at step 8 or 12 | permute the cells |
| 1 motif | One of 4 ops: transpose, inversion, retrograde, split transpose | rotate, mirror, retrograde | rate plans | reorder, swap halves, swap bits, add hats |
| 2 ornament | Adds up to 4 passing, neighbour or octave notes into sustains (p 0.48 each). Octave jump on step 8 or 12 (25%). | adds up to 3 letters | one rate change | up to 3 hats or snares |
| 3 fill | a 4-note scale run on steps 10-15 | 1 of 3 fixed patterns | step 12 change | **steps 12-15 overwritten by 1 of 4 fixed endings**, plus an optional hit on step 6 |
| 4 drift | Replays `min(gen, 32)` one-step mutations from the written bar, so cost is O(gen), and the walk restarts at gen 33. | rotate one letter | cycle the rate | toggle one bit |

**What none of the modes can do:**
- There is no memory across bars and no phrase position.
- Nothing is aware of the other lanes.
- There is no intensity arc. `gen` is only a seed, plus drift's length.
- There is no similarity measure.
- Varied notes cannot sustain over the bar line, and varied bars are not voice-fitted.

**Cost.**
- Measured natively (x64 `-O2`): 20-72 ns per lane-bar for modes 0-3, and up to about 1.1 us for drift at gen 32.
- The JS twin: 2-6 us, and 65-102 us for drift at gen 32.
- wasm and wasm2js are **not measured**.
- The sequencer charges 0 cart units. Tests assert units per tick equal a muted copy's. Time limits live only in
  the hand-run `music_bench.cjs`.
- The whole cost of a refresh lands on one tick.
- **A refresh is not once per bar.** `mu_step` regenerates all four lanes whenever `m.vary_bar != bar_idx`
  (line 803). `music_vary`, `music_transpose`, a section switch and a same-name `music()` with new content set
  `vary_bar = ~0u`, so the next step refreshes again. A cart that calls `music_vary` every tick therefore pays a
  full four-lane refresh on every step (up to 16 per bar), uncharged. So any cost bound must be stated **per
  refresh**, not per bar.
- Practical target from the map: a fixed bound of about 10k-20k simple integer operations per refresh for all
  four lanes together. That is roughly 10-40 us native, and 100-500 times today's cost.

**The JS twin.**
- `web/console/music_kit.js` lines 215-624 hold `varyBar(tune, lane, bar, gen)` and the helpers.
- `createVaryPlayer` (628-972) is the full sequencer twin.
- Tick-by-tick parity tests hold the C++ and JS equal (`dynamic_audio_and_sections`, `trace_queue_cue_parity`,
  `shipped_carts`). **`varyBar` has no size or hash pin.** The 5222-byte/`14cf697f` pin covers the non-vary
  `createPlayer`.
- The one absolute hash that vary output reaches is `audio_test.cjs` `PIN_GAME_MUSIC std@1/2/4`. That run of
  Last Ember reaches only the `play` tune's drums `fill` bars.

**The Music tool's generator** (`music_kit.js` 1780-2120). It is a separate, JS-only, authoring-time generator.
- **Chords:** fixed 4-chord progressions per mood.
- **Lead:** a motif plan of `A B A C`, or `A B A C A B A' D` for 8 bars. Rhythm comes from 12 templates.
  Intervals are drawn **uniformly** from `IVS = {-2,-1,-1,0,1,1,2}`. Strong beats and the motif ends snap to
  the chord. The tune's last note is a tonic-triad tone.
- **Bass:** 8 templates.
- **Drums:** mood bitmasks, plus hats by `(s*HATK) % 16 < HATK`. That is already the Euclidean form.
- **Voices:** `fitVoices` trims to 5 or fewer voices.
- **Version:** `GEN = 1` is stamped into each block, but `generate` and `reroll` do not branch on it.

**Carts that use vary.** 11 built-in carts plus 3 market carts (map section 6). A few usage notes:
- **scramble** is used only on 6 high-intensity lead sections: blaze_maze `solar`, ember_pinball `multiball`,
  ember_pong `clutch`, mosskeep `boss`, sunward `peril` and tidewatch `danger`.
- **Last Ember uses no scramble.** Its rules:
  - `title`: lead ornament, arp drift, drums fill.
  - `play`: lead ornament, bass drift, drums fill.
  - `storm`: lead motif, bass, arp drift, drums fill.
  - `tempest`: only bass drift, because the section writes its own lead, arp and drums rows and so inherits
    none of storm's rules for them.
- No shipped cart calls `music_vary`.

**Room for a new mode number.**
- The parser accepts 0..4. A headless test pins the rejection of `vary lead every 4 mode 5`
  (`console_headless_test.cpp` line 5889).
- `music_vary` clamps mode codes 5..7 to 4, so today they mean drift.
- So 3 codes are free. Using one changes the meaning of `music_vary(..., 5..7)`, and it updates that test.

---------------------------------------------------------------------------------------------------------------------

## 3. What the field offers

Read-status labels come from the research notes and are not upgraded here: **full**, **part** (named sections
read), **fetch-summary** (seen through a summarising fetch tool), **abstract**, **snippet** (search result
only). Full citations are in section 11.

### 3.1 Learned models, and what can be distilled from them

**Key works.**
- **Infilling transformers:**
  - Anticipatory Music Transformer: Thickstun et al. 2023/2024. Generates around fixed future "anchor" notes.
  - MIDI-GPT: Pasquier et al., AAAI 2025. About 20M parameters, with bar infilling and per-bar density,
    duration and polyphony controls.
  - MIDI-RWKV: Zhou-Zheng and Pasquier 2025/2026. Adapts style by tuning only the initial state.
  - Composer's Assistant 2: Malandro, ISMIR 2024. Controls for onset density, step-versus-leap propensity,
    pitch range and "rhythmic interest". The authors deliberately trained on permissively licensed files rather
    than Lakh.
- **Diffusion over piano rolls:**
  - Polyffusion: Min et al., ISMIR 2023. Inpaints masked parts of a roll.
  - GETMusic: Lv et al. 2023. Any-track-to-any-track.
  - Whole-song cascaded diffusion: Wang, Min and Xia, ICLR 2024. Form, then reduced lead sheet, then lead sheet,
    then accompaniment. Each bar carries a countdown to its phrase end.
- **Rule-guided sampling:** Stochastic Control Guidance, Huang et al., ICML 2024. Draw 16 candidates at each
  step, score them with rules that need not be differentiable, and keep the best. A note-density loss of 0.131
  against 2.486 unguided. With only 4 candidates the loss was 0.318.
- **Per-bar descriptors:** FIGARO, von Rütte et al., ICLR 2023. Density, mean pitch, mean duration and chord per
  bar give strong control.
- **Skeleton first:** WuYun (Zhang et al. 2023) and the Small Tunes Transformer (Lv et al., MMM 2025).
  - WuYun extracts a rhythmic skeleton by rule: metrical accents, and long notes on or across beats. That covered
    about 34% of notes, and it worked best as the first stage of generation.
  - The authors found objective metrics did not track musicality, so they relied on listening tests.
- **Bars that repeat:** Museformer, Yu et al., NeurIPS 2022. Each bar attends fully to "structure-related" bars
  at offsets 1, 2, 4, 8, 12, 16, 24 and 32, chosen from bar-pair Jaccard similarity statistics.
- **Statistics as tables:**
  - MelodyGLM (2023) mines salient melodic n-grams.
  - BPE for symbolic music (Fradet et al., EMNLP 2023) merges frequent token pairs.
  - LZMidi (Ding et al. 2025) is an LZ78 count tree, integer sampling, about 0.016 s per sample on a CPU.
- **LLMs and small models:**
  - ChatMusician (2024) and NotaGen (2025) are LLM-scale.
  - The smallest symbolic model with a stated size that the survey found is about 20M parameters (MIDI-GPT).
  - "On-device" in this literature means phones with megabytes of weights.
- **Game-music similarity:** Luo, Guo, Shi and Reiss, arXiv 2611.01047 (Oct/Nov 2026). Labels section pairs of
  game themes high, mid or low similarity, and conditions generation on the label.
  - Its cheap similarity measures: Jaccard over interval 3-grams, edit distance between contour strings, and
    cosine over the 16-position onset grid.
  - In its listening test (20 listeners after an attention check, 60 clips of 10 seconds), the mean ratings
    correlated best with the Jaccard overlap of three-interval sequences (r = 0.62). Contour edit distance
    reached r = 0.49 and the onset-grid cosine r = 0.22. **Read status:** I read the abstract; the numbers come
    from the HTML full text through a summarising fetch (Table 1, Table 4 and Table S6 as the fetch reported
    them), which I ran on 2026-12-20.
  - Consequence for this design: interval overlap, not "how many steps are equal", is the cheap measure with
    evidence behind it. Section 5.2 uses it in the property tests.

**Verdict.**
- **No model runs on the console.** A fixed-point MLP of under 1 KB is technically possible and bit-exact, as
  the ML note works out. But it would learn roughly what a count table plus rule scores already encode. It would
  also need a corpus, a training pipeline and two bit-equal inference paths.
- **There is a binding rule against mined tables.** `docs/planning/plan_MUSIC_KIT.md` 1.3 ("Ideas only")
  requires every table to be written for this project. A table mined from PDMX or Lakh is therefore out unless
  the user changes that rule.
- What transfers is the **structure** of these systems, as integer rules:
  - skeleton first, then decoration (WuYun)
  - a countdown to the cadence (whole-song diffusion)
  - related bars share treatment (Museformer)
  - generate K candidates and keep the best by rule score (SCG): measured in 5.2 and kept only for the
    authoring-time Music tool; on the console the rules go into masks and weights instead
  - per-bar descriptors as a similarity band (FIGARO, CA2)
  - fixed future anchors at the seam (AMT): the next written bar is free look-ahead here
  - style learned from the piece itself: count tables built from the cart's own written lane at generation
    time, with no shipped bytes (LZMidi's counts, MIDI-RWKV's "adapt the state")

### 3.2 Form and structure

**Key works.**
- Whole-song hierarchy (Wang, Min and Xia 2024): phrase types, and a countdown to the phrase end.
- Museformer (2022): repetition at power-of-two bar distances.
- Bhandari and Colton (EvoMUSART 2024, survey): long-range thematic development is still open, and the
  structural gains come from "plan, then generate".
- The algorithmic note adds:
  - grammars and L-systems: Prusinkiewicz 1986; Quick and Hudak 2013
  - quasiperiodic (Fibonacci-word) schedules: Ong 2020
  - pattern inheritance: Collins et al. 2016, Racchmaninof, "the location but not the content" of repeated
    patterns
- GenJam's measure operators: Biles 1999. Transposition, retrograde, inversion, retrograde inversion, rotation,
  sorting and smoothing.

**Verdict.** This is the largest gap and the cheapest to close. The plan can be recomputed from counters, so the
generator needs no state.

Two different position signals exist, and each has its own use:
- **Window position** `p` (0..Y-1 inside a `for Y` window) decides statement, answer or cadence. It needs
  `bar_idx`, which `mu_refresh_vary` already has, passed into the generator. That is an internal signature
  change in both twins.
- **Loop-bar position** `b` (the bar inside the section's loop, which the generator already receives) is what a
  listener hears as the phrase position. Vary windows rotate against the loop when the cycle is coprime with the
  loop length (map 2.3), so the window's last bar is often not the loop's last bar. A big drum ending on loop bar
  0 sounds like a mistake. So the full drum ending is gated on **both**: the window's last bar *and* a phrase
  end. An 8-bar loop counts as two 4-bar phrases, so its phrase ends are bars 3 and 7. With a cycle that is not a
  multiple of the phrase length, the gate accepts the last `gcd(cycle, phrase)` bars of a phrase, which every
  phase reaches. With a cycle that is a multiple of it, the gate accepts only the phrase's last bar (section 5.4,
  including the limit this sets after a section re-entry). Other window ends add a short pickup on top of the
  written steps.

Short windows limit the plan. A 2-bar window can only be (statement, cadence). A 1-bar window is a "single":
it gets the seam rule (its last note leads into the next written bar), but none of the cadence reductions.

**Pattern inheritance** means identical written bars get one seed key. It fires only when the identical bars fall
in the same window, which the algorithmic note checked: never for `title`'s identical lead bars 1 and 5. So it is
a minor item.

### 3.3 Constrained Markov and expectation models

**Key works.**
- Pachet, Roy and Barbieri, IJCAI 2011, part read. Compile constraints into a Markov chain through arc
  consistency plus backward renormalisation. On a chain, arc consistency alone makes the forward walk
  backtrack-free.
- Papadopoulos et al., CP 2015: exact sampling with belief propagation.
- Pachet, arXiv 2605.07839 (May 2026): exact regular-constrained variable-order Markov generation.
- Pachet, arXiv 2606.24911 (June 2026): signed pattern control.
  - It penalises chosen patterns, such as copied fragments, or rewards them.
  - The penalising branch reduced 8-gram self-reuse on Bach, Telemann and Weimar Jazz Database sources.
  - **I read both 2026 Pachet abstracts myself.**
- Papadopoulos, Roy and Pachet, AAAI 2014: high-order chains copy their training data.
- IDyOM (Pearce 2018): a short-term model learned from the piece being heard.
- **Melodic expectation.** Schellenberg et al. 2002, part read: the two-factor model.
  - PITCH PROXIMITY: smaller intervals are more expected.
  - PITCH REVERSAL: after a leap of 7 or more semitones, a change of direction is expected, and a return near the
    note before last scores extra.
  - von Hippel and Huron 2000 (snippet only): reversal after a skip is largely regression toward the middle of
    the range.
- Wave function collapse (Karth and Smith 2017): on a chain it is the same problem. It adds only "collapse the
  anchors first".

**Verdict.** **Strong, and the core of the scramble upgrade.**
- One walk solves "strong beats are chord tones", "no new big leaps", "stay in range" and "join the next bar".
- Over a 15-degree alphabet the domains are 15-bit masks.
- The backward pass is a few hundred operations. The forward walk is under about 2,000.
- Exact renormalisation would overflow 32-bit weights over 16 steps, so use the arc-consistency-only form.
- Full IDyOM, PPM or CTW use float logarithms and big tries: they fail on cost and on bit-exactness.
- With a one-tune training set, any order above 1 just copies the written bar. So use an order-1 interval
  histogram from the written lane as one weight term, not as the model.
- Pachet's 2026 repulsive-pattern idea maps to one cheap score term: penalise reproducing the written bar's own
  interval 3-grams beyond a band.
- **Weights must have contrast.** A weighted draw over up to 15 candidates is decided by the ratio between the
  favoured weight and the **sum** of the others. An additive weight on a base, clamped to a small range, cannot
  make one candidate dominate ten others. So hard rules go into the masks, and soft preferences use `1 << e`
  weights, where each exponent step doubles the weight (section 5.2).

**1/f (pink) pitch source: considered, kept as a candidate for one narrow use.**
- `docs/planning/plan_MUSIC_KIT.md` (the source table, the Voss and Clarke row) names a 1/f degree source as "a
  candidate for a later melody engine". It cites Voss and Clarke 1978 (listeners preferred 1/f-driven tunes to
  white-noise and 1/f^2 tunes) and the Voss-McCartney generator. **I did not read Voss and Clarke**; the claim
  is as the plan states it.
- **Fit.** The Voss-McCartney form sums a few random sources, where source j is redrawn every 2^j steps. It can
  be made stateless: source j at generation g is `vary_mix_seed(seed ^ 0x1F, lane, g >> j, 16 + j) % 3`, for
  j = 0..3 (`j` is in the key, so sources with equal `g >> j` still differ; keys 16-19 avoid the loop bars and
  keys 8, 12 and 15 used elsewhere), and the sum minus 4 lies in -4..+4. That is integer-only, 4 hashes, needs no replay, and is
  identical on every target.
- **Verdict.** Inside one bar it adds nothing that the walk's weights do not already give, because a 16-step
  bar is too short for a 1/f spectrum to matter. Across generations it is useful. As a slowly wandering offset
  of the walk's tessitura target `mean` (clamped to ±2 degrees), or of drift's direction bias, it gives windows
  that are correlated over minutes but never periodic, which helps the long tier-4 runs (section 6). Adopt it
  only as that one term, behind the listening review (R5, drift and scramble). It is also a cheap option for the
  Music tool's lead contour (section 7).

### 3.4 Rhythm

**Key works.**
- Toussaint 2005 (full or part): Euclidean rhythms. E(3,8) is the tresillo, and E(5,16) and E(7,16) are
  Brazilian necklaces.
- Morrill 2022: the closed form `((i+r)*k) % n < k`.
- Mutable Instruments Grids (Gillet), manual and code, fetch-summary. A per-step "level" is compared with a
  density threshold, so hits are added and removed in a fixed order. Its map is GPL and must not be copied. The
  idea needs no map.
- Syncopation:
  - Longuet-Higgins and Lee metrical weights, as restated by Smith and Honing 2006.
  - Witek et al. 2014: medium syncopation gives the most pleasure, an inverted U. The ranked drum additions
    therefore go to offbeats and sixteenths, which adds syncopation, and they never double an occupied beat
    (section 5.4).
- Rhythm similarity: Toussaint 2004. Hamming distance and the swap distance.

**Verdict.** **Strong for drums.**
- Euclidean patterns give a graded density family where today there are 4 stock endings.
- A ranked level map gives monotone density. That suits the "grows with speed" goal: raising intensity never
  reshuffles the groove.
- A 16-byte metrical weight table gives the skeleton and a syncopation measure for the tests.
- Lead re-timing onto E(n,16) is only **possible**. It can blur a hook whose rhythm is the identity. Keep it
  inside scramble at higher depth only.

### 3.5 Melody and motif

**Key works.**
- Riley, *In C* (full): identity-preserving transformations. Shift the alignment by an eighth or a quarter note,
  displace by an octave (up for short notes, down for long ones), augment, drop out.
- GenJam (Biles 1999): mutation operators, plus diversity operators because "convergence of any kind is a
  problem".
- Contour theory: Marvin and Laprade 1987, snippet only.
- Wolinski's "Mountain" (thesis 2019, full): learn the up, down and repeat counts and the mean jump of the
  composer's own melodies, then generate with them.
- Non-chord-tone types (Hutchinson, open textbook): passing, neighbour, appoggiatura, escape, anticipation,
  suspension.

**Verdict.** **Strong.**
- motif gains rotation, octave displacement by note length, augmentation of the first half as an answer bar,
  retrograde inversion, and sequence (the first half-bar moved up or down a step into the second half).
- scramble prefers the written contour signs by weight. I tested contour as a hard mask: with the skeleton
  pinned, 20% of bar-gens had an empty domain, and the median bar had only 8-11 distinct outputs over 64 gens
  (31 for the weighted form). So contour stays a soft preference.
- ornament chooses a non-chord-tone type and then a pitch.
- Each is tens of operations with no tables.

### 3.6 Harmony and voice leading

**Key works.**
- Huron 2001, "Tone and Voice" (snippet only).
- Hutchinson's non-chord-tone table.
- Disasterpeace's common-tone chord network in *Mini Motorways* (Game Developer 2022, fetch-summary): choose
  each chord by how many tones it shares with the previous one.

**Verdict.** Mostly **possible**.
- The harmony is one diatonic triad digit per bar, shared by all lanes, so the generator cannot re-chord.
- Two cheap uses:
  1. Strong-beat chord tones (a mask on regenerated notes) and typed weak notes (ornament).
  2. A lead "implied substitute chord" (snap to chord c+2, which shares two tones) at high depth only.
- The second needs listening, because in phrygian it can rub a half step against the bass.
- Lead-bass interval checks (no semitone against the bass on a strong beat) are possible because `sv` holds
  the written bass, but they pay little on chip voices. Defer them.

### 3.7 Tension and arcs

**Key works.**
- Lerdahl and Krumhansl 2007 (snippet only).
- Herremans and Chew, MorpheuS 2017/2019 (fetch-summary): spiral-array tension, matched by local search. Runs
  took minutes per piece.
- Navarro-Caceres et al. 2020: Tonal Interval Space.
- Farbood 2012 (abstract): the parameters that drive perceived tension are harmony, pitch height, onset
  frequency, tempo, rhythmic regularity and syncopation.
- MusIAC (Guo et al. 2022, abstract): per-bar tension as a control.

**Verdict.**
- The geometric models use floats and analysis trees. They are poor for the tick.
- **Farbood's list is the useful part.** The generator already controls onset density, pitch height,
  syncopation and weak-beat dissonance with integers.
- One integer **intensity level L (0..3)** per lane-bar can set all four at once (section 5.1). L comes from
  a ruler over `gen` and the rule's graded coverage. The window position changes only counts and placement on
  the cadence bar, never L.
- MorpheuS-style matching to a target tension curve fits only the authoring-time Music tool.

### 3.8 Adaptive game music

**Key works.**
- Collins's ten axes of variability (2008, as quoted by Wolinski 2019).
- Vertical layering keyed to an intensity value:
  - Pulse in *No Man's Sky*: per-track "interest" thresholds from 0 to 100 (Wolinski).
  - Elias "levels" (Crowley 2018).
  - The *Red Dead Redemption* stems were all in A minor at 130 bpm (snippet only).
- Left 4 Dead's director (Booth 2009, full): build up, sustain peak, peak fade, then relax for 30-45 s. "Constant,
  unchanging combat is fatiguing." That is about spawn pacing. Applying it to music is an inference.
- Incommensurable loops:
  - Eno 1996, *Music for Airports*: loops of 23 1/2, 25 7/8 and 29 15/16 seconds.
  - Wolinski's unlinked automation periods.
- Shuffle-without-repeat: the Elias "Shuffle" mode; Phillips on *Spyder*, with 30+ segments per level in random
  order.
- Spore with Eno (GameSpy 2008, fetch-summary): "composing in probabilities", with notes constrained to scales.
  The music tapers over a long session.
- Trackers and LSDJ: order lists of patterns, with a transpose per chain step.
- Quantized stingers: Rez, iMUSE (patent snippet), and middleware "agility".

**Verdict.**
- **Strong for Last Ember, and all of it is cart-side:**
  - coprime vary cycles (zero cost)
  - lane layering from speed
  - a pacing valley
  - a second written section for the long phase (tier 4), plus a key rotation per band with `music_transpose`
    (the tracker idea of a transpose per chain step, as in LSDJ)
- **Strong for the generator:** shuffle-bag operator choice. It is tiny and directly attacks perceived
  repetition.
- Tempo steps are too coarse in Ember (tps 7 to 6 is +17%) for continuous use. Keep them at tier changes, as now.

### 3.9 Endless runners

**What was found.**
- Schabert, Schubhan, Schmitz and Altmeyer, CHI PLAY '23 Extended Abstracts (ACM, 2023; venue and year from the
  DFKI publication page; I extracted the PDF text myself, n = 32, within-subjects). The music conditions were
  continuously increasing, decreasing or constant tempo, plus no music. Player performance showed no significant
  differences. Quoting its results: "constant music tempo causes lower perceived stress as opposed to increasing
  and decreasing music tempo", and "increasing music tempo is perceived as more motivating and fun than
  decreasing music tempo". Both changing conditions also caused "a more intense subjective feeling of increased
  difficulty".
- Hufschmitt et al. 2020 appears as reference [11] in Schabert et al. (not read). As Schabert et al. report it:
  in Tetris, a continuously rising tempo lowered performance and raised reported stress.
- The Oshka postmortem (2018, fetch-summary): an endless stacker with tempo steps of about 5 bpm that testers did
  not notice.
- BIT.TRIP RUNNER's layering is described only by reviews (snippet).

**What was not found.** No primary composer or developer source was found for Canabalt, Alto's Adventure, Temple
Run, Subway Surfers or Super Hexagon.

**Verdict.** The evidence specific to runners is thin. Last Ember should rely on the general, documented
techniques above: layering, pacing valleys, incommensurable cycles, resequencing and shuffled variants. Tempo
should change only at milestones.

---------------------------------------------------------------------------------------------------------------------

## 4. Recommendations, ranked

The ranking is by musical gain per cost. Costs are my estimates, in simple integer operations, from reading the
code and the designs in section 5. They are not measured. For comparison, today's worst case is drift at gen 32,
which is roughly 3,000-6,000 operations per lane per refresh.

| # | Change | Musical gain | Cost per bar (ops), bytes | Determinism risk | API impact | Carts affected | Effort |
|---|---|---|---|---|---|---|---|
| R1 | Phrase-aware context:<br>- window position and role (statement, answer, cadence; a 1-bar window is a single)<br>- per-window treatment seed (motif: operator and parameters; scramble: SHIFT or not, and which weaker beat may move at L1)<br>- shuffle-bag operator choice<br>- intensity level L = min(3, ruler(`gen`) + graded coverage 0..2) | Variations form phrases. Every return to the written bar is prepared. No operator repeats twice running. Depth has a rhythm across the minutes of a tune, and a cart can raise it through the share of bars it varies (table in 5.1). | About 100 per lane, plus 2 Fisher-Yates shuffles of 3-4 items. 0 bytes of tables. | Low. Integer counters only. The new inputs must be computed the same way in `mu_refresh_vary` and in `createVaryPlayer.refreshVary`. | None. The generator gains an internal argument in both twins. `EP.Music.varyBar` gains an optional fifth argument `ctx`. Its documented default is a **fixed position** (`pos 0`, `len 1`, a single; L from `gen` and the rule), not the sequencer's value. The sequencer's position cannot be derived from loop bar and `gen` when `for` exceeds the section length or after a section switch. Tests pass `ctx` explicitly. | Every cart with a vary rule, as each mode adopts it (stages 2-5). Repeated loop bars inside one window (for example `for 5` on a 4-bar loop) can now differ, because their roles differ; today they are identical. | M |
| R2 | Constrained re-pitching walk for scramble (lead and bass). Motif no longer uses it: its transforms are kept, with one deterministic chord rule on steps 0 and 8 (5.3) | Scramble keeps the rhythm and the notes on steps 0 and 8 at written pitch. The level opens the weaker beats (steps 4 and 12) to a chord tone within 2 and, at L3, widens the leap limit and allows SHIFT (half-bar swap). Measured on the 6 scramble sections (my reimplementation): notes changed 38/54/64% at L1/L2/L3 (REPITCH), beat notes moved 13/30/39%, leaps per bar 0.74/0.75/1.35 against 0.78 written, gen-to-gen+1 repeats 5.8/4.8/1.1%. Today: 76% changed, 83% of beat notes moved, 2.70 leaps. | About 2,500 for the lead (backward masks plus a forward walk over at most 16 onsets and 15 degrees, about 12 operations per weight). About 300 for the bass. 15 counters plus 32 bytes on the stack. One 8-byte proximity table. | Low to medium. Masks, shifts and exactly one weighted draw per onset, plus 2 treatment draws per window. Weights are `1 << e` with e in 0..10, so the total stays below 2^15. | None | The 6 scramble sections (blaze_maze, ember_pinball, ember_pong, mosskeep, sunward, tidewatch). Last Ember `tempest` through R6 (stage S2). | M |
| R3 | Integer property scores: interval 3-gram overlap, onset similarity J, contour breaks, leap excess, seam distance. Best-of-K only in the Music tool. | The CI checks of 8.1 measure what the listening test can be told to look for. I measured best-of-3 on the console (section 5.2): it removes about 0.2 leaps and 0.2-0.4 contour breaks per bar and pulls the output toward the written bar, so it is **not** recommended in the tick. | 0 in the tick. Test-only code. | Low (tests only) | None | None at run time | S |
| R4 | Drums from ranked additions and level-graded endings written on top of the written bar (fill; scramble and drift on drums) | Added hits are syncopation (pickups, offbeat kick, hats), never doubling an occupied beat; three priority tables rotate every 4 generations, so the first added hit varies (top first hit 28% of bars instead of 83%). Endings are ORed onto steps 12-15 (4 families times 3 levels), so no written hit is ever lost: 4.2/5.0/5.5 hits on steps 12-15 at levels 1-3 against 2.66 written (today's endings 4.0, the second reviewer's count). The full ending plays at a phrase end (an 8-bar loop is two 4-bar phrases), as late in the phrase as the cycle allows; its level counts aligned windows, so every level is reachable. Other window ends add a 2-step pickup on top of the written steps. | About 400-600. Tables: three 3 x 16 byte priority tables (144 bytes) and a 4 x 3 x 4 byte ending table (48 bytes). | Low. 48 fixed RNG draws in a fixed order; the family retry when an ending adds nothing is deterministic. | None | Every drums `fill` rule (all 11 built-in carts with vary, plus market `star_hopper`), including all three Last Ember tunes. With the phrase gate, a shipped `every 4 for 1` fill plays its full ending in 1 window of 4 (6-7 per 128 bars instead of 25) and a pickup in the others (5.4, question 6). Moves `PIN_GAME_MUSIC`. | S-M |
| R5 | Typed ornaments, targeted lead and bass fills, drift guards, and an optional stateless 1/f tessitura offset | Added notes are recognisable idioms (passing, neighbour, anticipation, escape). Fills aim at the next bar. Long drifts stay in range and density, and drift's wrap is continuous (gen 33 replays 31 mutations, not 1). | Ornament about 300. Fill about 150. Drift about +40 per replayed generation (about +1,300 at gen 32), with the precomputation hoisted out of the loop. 1/f offset: 4 hashes. 5-byte type-weight table. | Low | None | Every ornament, fill and drift user. Last Ember: all tunes. | M |
| R6 | Last Ember tune text and a cart driver for the whole run:<br>- coprime cycles in `title`, `play`, `storm` and `tempest`<br>- vary rules for `tempest` (its scramble rule never lands before S2)<br>- a filled `play` arp layer with 5 real volume steps<br>- coverage bands in `play` (speed, distance) and per storm tier<br>- tier 4: bands of 32 bars with a relax valley, a key rotation (+2, +4, +5 semitones), one escalation step after 6 bands, and a recommended second written section `surge` (own chords `0361`, varied by motif) alternating with `tempest` | The run builds with speed and distance. Tier 4, where a long run is spent, changes key every 43 s and density after about 4.3 minutes; with `surge` it also changes harmony and rhythm every other band. What a player hears per phase is in 6.2. | Engine 0. Cart: about 20 operations per tick, natives only on a band, tier or valley change. About 450 bytes of tune text (`surge` about 230). | None in the engine. The cart must not use `rnd()`, change traced game state, or branch on music return values (section 6.4). | None (existing natives) | Last Ember only. Moves `PIN_GAME_MUSIC`. The `< 20,000` framebuffer and globals parity must stay. Rebuilds the web modules (bundled carts are module inputs). | S-M |

**Not recommended now:**
- any neural model on the console, even a sub-KB fixed-point MLP
- LLM generation
- tables mined from a corpus (blocked by the originality rule, plan_MUSIC_KIT.md 1.3)
- full IDyOM, PPM or CTW
- geometric tension models in the tick
- cross-lane conditioning, for example the drums reading the varied lead. It is a real gain, but it couples lanes, so changing one lane's rule would change another lane's output. Revisit it after R1-R5 are pinned.
- a new mode number. Section 10, question 1, covers the case where the user wants the old output kept.
- best-of-K candidate selection in the tick (measured in 5.2: small gain, 3 times the cost, biased toward the
  written bar)

**Worst case per refresh after R1-R5, all four lanes** (a refresh is one regeneration of every lane; normally
once per bar, but once per step if a cart keeps invalidating it, section 2):
- lead: drift at gen 32, about 4,000-7,000 (the scramble walk is about 2,500; motif is about 300, since its
  chord rule is a bounded search on at most 2 notes)
- bass: about 1,500 (drift)
- drums: about 600
- arp: about 100

That totals at most about 9,000 operations per refresh, inside the map's practical target of 10,000-20,000. The
bound used everywhere in this report, including check 11, is **12,000 per refresh for all four lanes**. A cart
that calls `music_vary` every tick can make that up to 16 refreshes per bar; check 11 covers that case.

---------------------------------------------------------------------------------------------------------------------

## 5. Designs

**Notation.** The code is C-like pseudo-code. `W`, `L`, `t` and the weights are untuned starting values. All
arithmetic is on non-negative 32-bit integers or small signed ints. The JS twin uses `Math.imul`, `>>> 0`, its
`idiv` helper, and no `sort`. Arg-min and arg-max loops break ties by the lowest index.

**RNG.** Each bar draws a **fixed number** of RNG values in a fixed order, on both sides, even when a draw
is unused. The number may depend on the context and the written bar (both twins see the same), never on an
earlier draw's outcome. That way, no branch can make the C++ and JS streams diverge.

### 5.1 Shared context (R1)

`mu_refresh_vary` already has `bar_idx`. It computes a small context per lane and passes it to the generator.
Nothing is stored in `Music`.

```
struct VaryCtx { uint32_t gen; uint8_t pos, len, role, level, cov; };   // internal only

int vary_ruler(uint32_t g):                 // g >= 1; 0,1,0,2,0,1,0,3 for g = 1..8
    d = 0; while (g % 2 == 0 && d < 3) { g /= 2; ++d; } return d       // explicit loop, no __builtin_ctz

int vary_cov(X, Y):                         // graded coverage: the share of the cycle the rule varies
    if Y == 0: return 2                     // `for 0` varies every bar from bar X on: full coverage
    return (4*Y >= X+Y) + (2*Y >= X+Y)      // 0: under 1/4; 1: 1/4 up to 1/2; 2: half or more

VaryCtx vary_ctx(const VaryRule& vr, uint32_t bar_idx, uint32_t gen):   // called only when gen > 0
    X = vr.every; Y = vr.for_bars
    if Y > 0: pos = bar_idx % (X+Y) - X;  len = Y
    else:     pos = bar_idx % X;          len = X      // with `for 0`, gen = bar_idx / X: X bars share a gen
    role  = (len == 1) ? SINGLE : (pos == 0) ? STATEMENT : (pos == len-1) ? CADENCE : ANSWER
    cov   = vary_cov(X, Y)
    level = min(3, vary_ruler(gen) + cov)                // the role never changes the level
```

- **One cadence adjustment, in counts only.** The level is the same on every bar of a window. A CADENCE bar
  (the last bar of a window of 2 or more bars) adds one ornament note fewer and keeps steps 12-15 free of
  decoration except the approach note (5.5). A SINGLE bar (a 1-bar window) gets the seam rule but no reduction.
- **The level per rule shape.** Rules counted from the bundled carts (`console/carts/*.ember`) and the 3 market
  carts: distinct (cart, tune or section, lane) rule lines as written. A tune text repeated within one cart counts
  once, and rules a section inherits from `main` are not counted again.

| Rule shape `every/for` | Varied share | cov | L for gen 1..8 | Rule lines |
|---|---|---|---|---|
| 4/1, 5/1, 8/2, 10/2 | 1/5, 1/6, 1/5, 1/6 | 0 | 0 1 0 2 0 1 0 3 | 21: drums fills such as cinder_run and ember_pong (4/1), Last Ember `storm` drums (5/1), arp drifts (8/2), Last Ember `title` drums (10/2) |
| 4/2, 6/2, 8/4, 2/1 | 1/3, 1/4, 1/3, 1/3 | 1 | 1 2 1 3 1 2 1 3 | 76, including the scramble rules of ember_pong `clutch`, mosskeep `boss`, sunward `peril` and tidewatch `danger` (4/2) |
| 4/4 | 1/2 | 2 | 2 3 2 3 2 3 2 3 | 7, including the scramble rules of blaze_maze `solar` and ember_pinball `multiball` |
| any `for 0` | all | 2 | 2 3 2 3 ... | none shipped |

  So the shipped scramble rules reach L1-L3, never L0. A cart raises L by raising the varied share of the cycle,
  for example with `music_vary` (6.3). A gen-8 window comes after 8 cycles: 48 bars for 4/2, 96 for 8/4.
- Write the ruler and every `gcd` as explicit loops. Do not use `__builtin_ctz`, which wasm2js lowers
  differently.
- `cov` makes the rule's own coverage an intensity input that uses existing parameters. Whether this reading of
  `every` and `for` is acceptable is question 2 in section 10. Without it, `level = vary_ruler(gen)`, and the
  6.3 driver would lose its level lever, keeping only the varied share.

**Treatment seed.** The statement and answer bars of one window share an operator and its parameters:

```
rng_t = VaryRng(vary_mix_seed(seed, lane, gen, 8))     // key 8 never collides with loop bars 0..7
rng_b = VaryRng(vary_mix_seed(seed, lane, gen, bar))   // per bar, as today
```

What each mode draws from `rng_t`, always in this order and always all of them, whatever the level:
- **scramble (lead):** `d0 = rng_t.next()` (SHIFT when `level == 3 && (d0 & 1)`), then `d1 = rng_t.next()`
  (at L1 the weaker beat that may move is step 12 when `d1 & 1`, else step 4).
- **motif (lead):** `h`, `a`, `r2` (5.3).
- **drums:** no treatment draw. Their table and ranking are keyed on `gen >> 2` (5.4).

In motif the same transposition or rotation is applied to written bars 0, 1 and 2, which gives a sequence the
ear can follow. That is Museformer's "related bars repeat", made stateless. The chord rule that follows is
deterministic and has no draw, so it cannot break the sequence (5.3). In scramble, every bar of a window moves the
same weaker beat, or every bar is a SHIFT. The cadence bar uses the same treatment, then applies the cadence rule
below.

**Shuffle bag over windows.** It picks an operator from a mode's K options, so no operator repeats in consecutive
windows (Elias Shuffle, Phillips):

```
int fy_shuffle(K, rng) -> a[K]:              // a = 0..K-1; for i = K-1 down to 1: j = rng.range(i+1); swap(a[i], a[j])
int vary_bag_op(seed, lane, idx, K):         // idx >= 1 (a gen, or an aligned-window index), 2 <= K <= 4
    if K == 2: return (idx - 1 + (vary_mix_seed(seed ^ 0xBA6u, lane, 0, 15) & 1)) & 1   // strict alternation
    blk = (idx-1) / K; i = (idx-1) % K
    bag = fy_shuffle(K, VaryRng(vary_mix_seed(seed ^ 0xBA6u, lane, blk, 15)))   // K-1 draws
    if blk > 0:
        prev = fy_shuffle(K, VaryRng(vary_mix_seed(seed ^ 0xBA6u, lane, blk-1, 15)))
        if bag[0] == prev[K-1]: swap(bag[0], bag[1])   // no repeat across the block boundary
    return bag[i]
```

- The swap check runs for every `i`, not only `i == 0`, so every index reads the same, fixed-up bag.
- For K >= 3 the fix-up swaps positions 0 and 1 only, so the previous bag's last element (position K-1 >= 2) is
  the same before and after its own fix-up. Reading the unfixed previous bag is therefore exact.
- For K = 2 the swap would move the last element, so the fix would need the whole chain of earlier bags. K = 2
  uses strict alternation instead.

**Seam target** `t`. This is the next written bar's first lead onset (or first bass onset), read from `sv` with
`(bar+1) % bars` in the same section. **It is used only on CADENCE and SINGLE bars**, in every mode. On STATEMENT
and ANSWER bars `t = -1` (no seam). Ornament has one exception: on any bar it uses `t` as the note after the bar's last onset (`nxt`), for its
PASSING, ESCAPE and ANTICIPATION types (5.5).
- On the last bar of a `for Y` window the next bar is written, so `t` is exact.
- With `for 0` rules a cadence bar is followed by another varied bar, and with `every 1` every bar is a single.
  In both cases `t` is the written pitch, which the varied next bar may not keep.

**Cadence rule** (lead, every mode except drift). On CADENCE and SINGLE bars:
- **scramble:** if `t` exists and the last onset is not pinned, its domain is masked to within 2 degrees of `t`.
- **fill:** the run's target is `t`.
- **ornament:** the approach note is an ANTICIPATION of `t` on step 15.
- **motif:** if `t` exists and the last onset of the transformed bar is more than 2 degrees from `t`, that onset
  moves to the in-mask degree within 2 of `t` that is nearest to it (ties toward `t`). This is deterministic and
  has no draw. Motif has no walk, so this is its only seam.
- If `t` does not exist, the same applies with the chord root (degree `c` or `c+7`, whichever is nearer).
- On CADENCE bars only: no decoration on steps 12-15 except that approach note.
- Bass: the last onset is `f` or `o` when the next chord differs from this one, `r` otherwise.

**Skeleton** (lead). WuYun's rhythmic skeleton, in integers:

```
skel_mask(orig):                       // 16-bit step mask
    for each onset at step s with in-bar run r (1 + following '.'):
        if s % 4 == 0 || r >= 3: mark s
    mark the first onset
    while popcount > 6: unmark the marked step with the lowest (W[s]*4 + r), ties -> highest step
```

`W = {4,0,1,0,2,0,1,0,3,0,1,0,2,0,1,0}` is the 16-byte metrical weight table (the Longuet-Higgins and Lee
hierarchy for one bar of sixteenths).

- **Pinned notes.** In ornament and on steps 0-9 of the lead fill every skeleton note keeps its written pitch.
  In scramble the skeleton minus the level's *opened* weak beats is pinned (5.2):
  - always pinned: steps 0 and 8, and long notes off the beat
  - at L1: one of steps 4 and 12 may move, chosen per window
  - at L2-L3: both may move

  An opened beat may only become its written pitch or a chord tone within 2 degrees of it. Pinned notes get no
  chord snap. The chord rule applies only to notes the generator regenerates. This matters because composers
  often put non-chord tones on the beat. Using the code's triad rule (`vary_is_chord`), I count 67 of the 123
  on-beat lead onsets in the 6 scramble sections as non-chord tones, and 171 of 389 in the 16 motif sections (my
  counts from the tune text). A "snap unless already a chord tone" rule would rewrite almost half of the beat
  notes on every varied bar.
- **Motif** transforms skeleton notes like any other note, because its identity is the transform. It snaps only
  on steps 0 and 8, and only where the source note was a chord tone (5.3). Drift lets strong-step notes move at
  most 2 degrees (5.5).

### 5.2 Scramble (R2; why there is no best-of-3)

**Lead.** Two draws from `rng_t` per window, always made, pick the treatment (5.1). The treatment is one of
SHIFT and REPITCH.

**SHIFT** applies at L3 when `d0 & 1`: half of the L3 windows. That is 1 window in 4 for a cov-2 rule and about
1 in 8 for a 4/2 rule.
- It rotates the written bar by 8 steps. This is the cell permutation (2,3,0,1), the only one of today's cell
  permutations that keeps every beat on a beat and the strong beats (steps 0 and 8) on strong beats.
- If the rotated step 0 is `.`, it is re-attacked with the pitch sounding at written step 8.
- REPITCH then runs on the rotated bar **at L1 strength**: L1's pins, leap limit and KEEP. The swap is the
  change, and the pitches stay close to the swapped bar.
- SHIFT is the one bounded rhythm operator kept from today's scramble. It changes the onset pattern whenever the
  two halves differ in rhythm. At L3 the onset pattern differs from the written bar in 19% of all bar-gens on
  the scramble sections, and only SHIFT can cause that.
- **Why not today's full cell permutation.** It moves weak-beat cells onto the downbeat, and its snap then
  rewrites them. On the 6 scramble sections today's scramble moves 83% of beat notes and gives 2.70 leaps per
  bar, against 0.78 written (my port of lines 196-230). That is the recognisability problem the brief names.

**REPITCH** applies otherwise. It keeps the written rhythm exactly.

Today's single-onset rule (move by +2/-2/+4/+7 and snap) stays for bars with one onset.

```
walk(ref, ctx, d1, rng):        // ref: the written bar, or the rotated bar under SHIFT (then level := 1 here)
    pos[], deg[], run[] <- onsets of ref (n >= 2);  sk = skel_mask(ref)
    open = level >= 2 ? {4, 12} : level == 1 ? {(d1 & 1) ? 12 : 4} : {}     // weaker beats the level opens
    lo = max(0, min(deg) - 2); hi = min(14, max(deg) + 2)
    maxleap = clamp(max |deg[i+1] - deg[i]|, 2, 5) + (level == 3 ? 1 : 0)
    hist[15] <- interval counts, clamped to -7..+7, between consecutive onsets of the active section's written
                lead row read as ONE sequence: across bar lines and across rests ('-' and '.' are skipped),
                with no wrap from the last bar back to the first
    mean = idiv(sum(deg), n);  csign[i] = sign(deg[i] - deg[i-1]) for i >= 1
    p0 = last written onset of the previous loop bar (wrapping in the section), or -1
    t  = (role == CADENCE || role == SINGLE) ? the seam target (5.1) : -1
    SCALE = in-mode degrees in lo..hi;  CHORD = SCALE & chord tones of c (vary_is_chord)

    // --- unary domains: hard rules are 15-bit masks ---
    for i:
        dom[i] = pos[i] in sk && pos[i] in open ? bit(deg[i]) | (CHORD & near(deg[i], 2))   // opened weak beat
               : pos[i] in sk                  ? bit(deg[i])                                 // pinned
               : pos[i] % 4 == 0               ? (CHORD ? CHORD : SCALE)
               :                                 SCALE
    if t >= 0 and pos[n-1] not in sk:  d = dom[n-1] & near(t, 2); if d: dom[n-1] = d     // seam

    // --- backward pass: arc consistency on the chain ---
    ok[n-1] = dom[n-1]
    for i = n-2 .. 0: ok[i] = dom[i] & spread(ok[i+1], maxleap)  // spread = OR of shifts -k..k, & 0x7fff
    if any ok[i] == 0: relax in this order, recomputing ok after each step, before any draw:
        1. drop the seam mask;  2. maxleap = 7;
        3. open each single-bit domain next to an empty ok[] to SCALE, and repeat until no ok[] is empty.
           Step 3 always ends: once every domain is SCALE, ok[] cannot be empty.

    // --- forward walk: exactly one rng draw per onset ---
    prev = p0; prev2 = -1
    for i = 0 .. n-1:
        cand = ok[i] & (i > 0 ? spread(bit(prev), maxleap) : 0x7fff)   // p0 enters only through the weights
        total = 0; for d in cand ascending: w[d] = 1 << e(d, prev, prev2, i); total += w[d]
        r = rng.range(total); pick the first d (ascending) where the running sum exceeds r
        out[pos[i]] = d; prev2 = prev; prev = d

    // --- the unchanged-bar rule (REPITCH only; no draw) ---
    if out == ref:
        1. change the earliest unpinned onset to the degree in ok[i] nearest its written degree (ties -> lower)
           that keeps both neighbours within maxleap;
        2. if no unpinned onset can change: move the weakest pinned note other than the first onset (lowest
           W[s]*4 + run, ties -> highest step) to the nearest in-mask chord tone other than its pitch
           (ties -> lower), or, if there is none, the nearest in-mask degree. No leap test.
```

`cand` is never empty. `prev` is in `ok[i-1]`, which is a subset of `spread(ok[i])`, so some degree in `ok[i]` lies
within `maxleap` of `prev`.

```
PROX[8] = {1, 0, 1, 2, 3, 4, 5, 6}     // by degrees moved: repeat, step, third, fourth, ... (8 bytes)
KEEP[4] = {1, 0, -1, -2}               // by level (the effective level: 1 under SHIFT)

e(d, p, q, i):                         // all in scale degrees
    e = 6
    if p >= 0:
        e -= PROX[min(|d - p|, 7)]                                          // proximity (Schellenberg)
        if q >= 0 && |p - q| >= 3: e += (sign(d - p) != sign(p - q)) ? 1 : -1  // turn after a leap
        if hist[clamp(d - p, -7, 7) + 7] >= 2: e += 1                       // an interval the tune uses
        if i > 0 && sign(d - p) == csign[i]: e += 1                        // the written contour, soft
    if |d - mean| > 3: e -= 1                                              // tessitura (R5 may offset mean)
    if d == deg[i]: e += KEEP[level]
    return clamp(e, 0, 10)
```

- **Contrast.** One exponent step doubles a weight. A step against a 4-degree leap is 2^6 : 2^3 = 8:1, before
  the other terms. The total is below 16 x 2^10 = 2^14.
- **Cost.** Building `hist` is at most 128 steps. The backward pass is at most 16 x 11 shifts. The forward walk
  is at most 16 x 15 exponent evaluations of about 12 operations each. That totals about 2,500 operations.

**Measured in my second reimplementation.** These runs use the 6 scramble sections (32 bars), gens 1..64, the
level forced, and a STATEMENT role, so there is no seam. "Beat notes" are the onsets on steps 0, 4, 8 and 12.
"Today" is my port of lines 196-230. "Rev 1" is the walk of the first revision.

| Design, level | Notes changed per bar (share of onsets) | Beat notes moved | Changed notes that move 1 degree | Distinct outputs per bar over 64 gens: median, minimum, bars with 11 or fewer | Exact repeats, gen to gen+1 | J median | Leaps per bar (written 0.78) |
|---|---|---|---|---|---|---|---|
| Today | 5.53 (76%) | 83% | 23% | 48, 31, 0 | 1.9% | 25 | 2.70 |
| Rev 1, L1 / L2 / L3 | 2.15 / 2.48 / 2.75 (29 / 34 / 38%) | 0% | 63-66% | 34.5 / 34 / 29, minimum 3, 8-9 bars | 11.4 / 10.4 / 9.2% | 75 / 62 / 62 | 0.72-0.73 |
| New, L1 | 2.79 (38%) | 13% | 57% | 44.5, 8, 3 | 5.8% | 62 | 0.74 |
| New, L2 | 3.96 (54%) | 30% | 54% | 47, 8, 4 | 4.8% | 42 | 0.75 |
| New, L3, REPITCH windows | 4.69 (64%) | 39% | not split out | not split out | 2.6% | not split out | 1.35 |
| New, L3, all windows (SHIFT in about half) | 5.46 (75%), counted step by step against the written bar, so a swapped half counts as changed | 60% (same caveat) | not measured | 56, 24, 0 | 1.1% | not measured | 1.24 |

- **The level is now a lever.** From L1 to L3 the changed share goes 38%, 54%, 64%, and the beat notes moved go
  13%, 30%, 39%. The rev-1 walk moved 29% to 38% of notes and never a beat note. Steps 0 and 8 never move in
  REPITCH, except through the counted unchanged-bar fix-up (step 2), which can move one pinned note, so every varied bar keeps its downbeat and its mid-bar note. With the rhythm also kept, that is the
  recognisability floor.
- **On `tempest`** (4 bars, seed 3331) the same design changes 45% of notes at L1, 61% at L2, and 79% at L3
  (67% in REPITCH windows). It moves 16%, 36% and 61% of beat notes. No gen repeats the previous one exactly.
  Its eighth-note runs leave more room than the scramble sections.
- **Bars with 11 or fewer distinct outputs.** At L1 and L2 these are the same few bars: `solar` 3 and 7,
  `clutch` 7, and `multiball` 3 at L2. They all end in a rest and have only 2 onsets outside the skeleton, so
  most of each bar is pinned. Check 9 excludes such bars by that rule (8.1).
- **Leaps.** The mean leap count stays at the written rate at L1-L2 (0.74 and 0.75 against 0.78). Per bar,
  `leapx` (leaps added over the written bar, never negative) averages 0.16 and 0.18, because some bars gain a
  leap while others lose one. At L3, where the leap limit widens on purpose, leaps rise to 1.35 per bar in
  REPITCH windows, and `leapx` averages 0.74 with REPITCH forced on every window.
- **Relaxation.** None at L1 or L2. At L3 it occurs only in SHIFT windows, where the rotated bar joins two notes
  further apart than the leap limit. Step 3 fired 34 times on the scramble sections. Over the whole lead corpus at L3 (305 bars, 64 gens), SHIFT
  needed step 2 in 204 bar-gens and step 3 in 66, out of about 9,600 SHIFT bar-gens.
- **What this does not show.** The interval 3-gram overlap with the written bar (`I3`, Luo et al.'s best-rated
  measure) has a median of 0 at L1-L3. Its 75th percentile is 12, 0 and 0, and its 95th percentile is 66, 25 and
  12 (my run). Changing 3 to 5 notes of an 8-note bar breaks most three-interval sequences. Luo et al. used the
  measure over whole sections, where the written bars dominate, and I did not compute it that way. So per bar,
  recognisability rests on the kept rhythm, the pinned downbeat and mid-bar notes, and the contour preference.
  The listening review decides whether that is enough (8.2, rubric questions 1 and 2). If it is not, the cheapest lever
  is to open no beat at L1 (`open = {}` at L1). I did not measure that variant; the first revision's walk, which
  opened none, changed 29% of notes at L1.

**Contour as a hard rule was tried and dropped** (first revision). An earlier draft had a CONTOUR operator that
made the written contour signs a mask on all onsets but one. Measured with the skeleton pinned, 617 of 3,072
bar-gens (20%) had an empty domain, and the median bar had 8-11 distinct outputs over 64 gens. The soft contour
term in REPITCH stays.

**Repair mode is gone.** The first revision ran the walk in a "repair mode" after motif's transforms and after
SHIFT. Repair redrew every strong-step note that was not a chord tone, at random per bar. The second review
measured it on the 16 motif sections. It opened 26% of the notes of an untransposed bar and changed 44% of its
beat notes, and since the redraw differed per bar, a treatment shared across a window did not sound like a
sequence. Motif now uses a deterministic chord rule on two steps (5.3). SHIFT keeps its written pitches and runs
REPITCH at L1 strength.

**Bass.** The same machinery over the 4 letters `r t f o`:
- Domains: step 0 must be `r` or `o`. Skeleton letters (step 0, and runs of 4 or more) keep their written letter.
- Exponent: `3 + min(3, count[prev][x])` from a 4 x 4 transition count of the written bass row, plus `KEEP[level]`
  for the written letter, with `1 << e` weights.
- The cadence rule applies.

**Arp.** As today. **Drums.** As today (cell permutation), plus R4's ranked additions at L >= 2.

**Why there is no best-of-3 in the tick.** This was measured on the **first revision's** walk, on the 48-bar
corpus; it was not repeated for the second. I ran best-of-3 (three per-bar streams keyed
`vary_mix_seed(seed, lane, gen, bar) ^ (k * 0x9e3779b9u)`, lowest score wins, lowest k on a tie) with two
scores.
- **Score A**: an onset-J band per level, interval 3-gram overlap, contour agreement and leap excess. 67-78% of
  cases had a unique minimum. Against candidate k = 0 it removed 0.14-0.19 leaps per bar and added about 0.5
  contour agreements per bar. But it also lowered the changed notes per bar (2.0 to 1.7 at L0), so it partly
  undid the level. The J band's lower edges were unreachable, because the skeleton pins about half the onsets
  (J >= 40 in every case).
- **Score B** (defects only): leap excess over the written bar, contour breaks beyond a per-level allowance
  of {1, 2, 3, 4}, and the seam distance. All three candidates tied in 22-33% of cases. It removed 0.18-0.21
  leaps and 0.19-0.43 contour breaks per bar, and changed notes still fell from 2.0 to 1.8 at L0.
- **Decision (D2's drop branch).** The weights already carry these preferences. A further 0.2 leaps per bar does
  not pay for 3 times the cost and a third more determinism surface. The console draws once. The score functions
  become the tests of 8.1, and best-of-K is used where cost does not matter: the Music tool's `reroll` (7).

**Score functions** (integer, shared by the tests and the Music tool):

```
J(cand, ref)      = idiv(100 * onsets with equal pitch, n)       // onsets only, never rests or sustains
I3(cand, ref)     = idiv(100 * |A & B|, max(1, |A | B|))        // A, B: sets of three-interval sequences
                                                                   // (two-interval if n < 4)
breaks(cand, ref) = count of i >= 1 with sign(cand[i] - cand[i-1]) != csign[i]
leapx(cand, ref)  = max(0, leaps(cand) - leaps(ref))             // leaps: intervals of 3 or more degrees
seam(cand)        = |last onset - t|, when the last onset was regenerated and t >= 0
```

### 5.3 Motif (R1)

**Operators.** The bag permutes 4 slots, and the slot picks one of 8 operators. The treatment draws come from
`rng_t`, always all three, in this order:

```
h = rng_t.next(); a = rng_t.next(); r2 = rng_t.next()
slot = vary_bag_op(seed, 0, gen, 4);  op = slot + 4 * ((h >> slot) & 1)            // 0..7
tr = {-2,-1,1,2}[a & 3];  tr2 = {-2,-1,1,2}[(a >> 2) & 3]
rot = (r2 & 1) ? 8 : 4;   sdir = (r2 & 2) ? 1 : -1
piv = idiv(min(deg) + max(deg), 2)                       // the bar's centre, so inversions stay in its range
op 0 transpose:            d' = vary_scale_step(mode, d, tr)                         src[i] = i
op 1 inversion:            d' = vary_snap_scale(mode, 2*piv - d, d > piv ? -1 : 1)  src[i] = i
op 2 retrograde:           pitches reversed over the same rhythm                    src[i] = n-1-i
op 3 split transposition:  tr on steps 0-7, tr2 on steps 8-15                       src[i] = i
op 4 sequence:             steps 8-15 := steps 0-7 moved by sdir scale steps        (no chord rule)
op 5 retrograde inversion: op 1 applied to the retrograde                          src[i] = n-1-i
op 6 rotation by rot:      re-attack step 0 with the sounding pitch if it is '.'    (no chord rule)
op 7 octave displacement:  d + 7 on runs <= 2 when d + 7 <= 14; d - 7 on runs >= 4 when d >= 7; else d
```

Inversion is about the bar's centre, not the first note. Today's code inverts about the first note and lets
`vary_snap_scale` clamp the result. In my run the old pivot turned `storm` bar 0 into `4.1.0..00.0.1.4.`: five
notes clamped onto degree 0.

**Chord rule (deterministic, no draw, replaces the repair walk).** It applies only to output onsets on steps 0 and
8, and only for operators with a source map (0, 1, 2, 3, 5 and 7). If the **source note**, meaning the written
onset this onset's pitch came from, was a chord tone of the bar's chord and the new pitch is not, the new pitch
moves to the nearest in-mask chord tone. The search order is `0, +dir, +2dir, +3dir, -dir, -2dir, -3dir`, with
`dir = sign(new - source)`, or -1 when they are equal. Every other transformed note is kept exactly, including
written non-chord tones and everything on steps 4 and 12.

Measured on the 16 motif lead sections of the bundled carts (104 bars, 389 beat onsets, 171 of them written
non-chord tones). Each bar was transposed by ±1 and ±2 with `vary_scale_step`. "Beat notes kept" means the beat
onsets that equal the transposed pitch.

| Rule | +1 | -1 | +2 | -2 | Beat onsets that are non-chord tones afterwards (written: 171 of 389) |
|---|---|---|---|---|---|
| Today: snap every strong step with `vary_snap_chord` (down first) | 34% | 36% | 50% | 46% | not counted |
| Snap all four beats, source chord tones only, direction first | 46% | 50% | 83% | 77% | 44 to 128 |
| **Chosen: steps 0 and 8 only, source chord tones only, direction first** | **68%** | **71%** | **90%** | **85%** | 132 to 156 |
| No chord rule (range and mode only) | 100% | 100% | 100% | 100% | 193 to 256 |

- **Why the chosen rule.**
  - A transposed bar keeps 68-90% of its beat notes exactly.
  - Every changed beat note moves in the transposition's direction, except at the bottom of the range: in the
    downward transpositions, 49 of the 389 beat notes sit on degree 0, where `vary_scale_step` stops, as today.
  - The result has slightly fewer non-chord beats (34-40%) than the composer's own bars (44%), so it is no more
    dissonant than the written tune.
  - Dropping the rule keeps 100% but raises the non-chord beats to 50-66%. Snapping all four beats keeps only
    46-50% of the beat notes on a ±1 transposition.
- **Sequences survive.** The rule has no draw, so bars that share a treatment are transformed identically. A
  window plays the same transform on successive written bars.
- **Cadence.** On CADENCE and SINGLE bars the deterministic seam move of 5.1 applies to the last onset.
- **Augmentation.** In windows of 3 or more bars, the ANSWER bar at window position 1 (and only that one) plays
  the transformed bar's first half stretched over the whole bar: `out[2i] = x[i]`, `out[2i+1] = '.'`.
- **Unchanged bar.** If the output equals the written bar (for example a retrograde of a palindrome), op 0 with
  `tr` is applied instead.
- **Motif on bass, arp and drums** is unchanged from today.

**Cost.** About 300 operations: one pass over at most 16 onsets, plus at most 2 bounded searches of 7 degrees.

### 5.4 Drums: ranked additions and endings on top of the written bar (R4)

```
PRI[3 tables][3 voices][16 steps] (144 bytes; 0 = never; no kick or snare on 0, 4, 8, 12):
                 step 0 1  2  3  4 5  6  7  8 9 10 11  12 13 14 15
  T0 pickup   kick    0 0  5  3  0 0  7  3  0 0 11  3   0  0  8  0
              snare   0 2  2  7  0 2  2  9  0 2  2  7   0  5  4 12
              hat     0 8 10  8  0 8 10  8  0 8 10  8   0  8 10  8
  T1 offbeat  kick    0 0  3  6  0 0  4  3  0 0  5  9   0  0 11  2
              snare   0 3  2  4  0 2  6  3  0 2  2  4   0 10  3  7
              hat     0 5  8  5  0 5  8  5  0 5  8  5   0  5  8  5
  T2 drive    kick    0 0  2  3  0 0  5  2  0 0  4  3   0  0  3  0
              snare   0 2  2  6  0 2  2  5  0 2  2  6   0  4  3  7
              hat     0 11 9 11  0 11 9 11  0 11 9 11   0 11  9 10

drums(orig, ctx):
    maxpop = max popcount of any step of orig                      // voice guard
    pri = PRI[vary_bag_op(seed, 3, (gen >> 2) + 1, 3)]             // one table per 4 generations, no repeat
    r = VaryRng(vary_mix_seed(seed, 3, gen >> 2, 12))              // ranking stable for 4 generations
    for s in 0..15, v in {kick, snare, hat}: key[s][v] = 4*pri[v][s] + (r.next() & 7)  // 48 draws, fixed order
    end = (mode == fill && (role == CADENCE || role == SINGLE))
    lim = end ? 12 : 16                                            // an ending owns steps 12-15
    A = {1, 2, 3, 4}[level]                                        // hits to add; never 0, so the bar differs
    repeat A times: add the (s, v), s < lim, with the highest key such that
        pri[v][s] > 0 and v is not set at s
        not (s % 4 == 0 and out[s] != 0)                            // never stack on an occupied beat
        popcount(out[s]) < maxpop, and at most one added hit per step
        ties -> lowest s, then lowest v
    if end:
        cyc = Y > 0 ? X + Y : X
        ph  = bars == 8 ? 4 : bars                                // an 8-bar loop is two 4-bar phrases
        gp  = gcd(cyc, ph)                                         // explicit loop, no intrinsic
        if gp < ph: full = (b % ph >= ph - gp); P = ph / gp        // window ends visit every residue class
        else:       full = (b % ph == ph - 1);  P = 1              // every window ends on the same phrase bar
        if full: k = idiv(gen - 1, P) + 1                          // index of this aligned window
                 fam = vary_bag_op(seed, 3, k, 4); lvl = min(3, 1 + cov + min(2, vary_ruler(k))); steps = 12..15
        else:    fam = vary_bag_op(seed, 3, gen, 4); lvl = max(1, level);                     steps = 14..15
        for try in 0..3:                                           // deterministic, no draw
            x = out; ending(x, ENDING[(fam + try) % 4][lvl - 1], steps)
            if x != out: break                                     // the ending must add at least one hit
        out = x

ending(out, pat, steps):     // OR the pattern onto the written steps; nothing written is ever removed
    for s in steps:
        add = pat[s - 12] & ~out[s];  v = out[s] | add
        for bit in (hat, kick, snare): if popcount(v) > maxpop and (add & bit): v &= ~bit; add &= ~bit
        out[s] = v
```

`ENDING[4][3]` holds the hits *added* on steps 12-15: 4 families times 3 levels times 4 drum characters, 48
bytes. Level 0 is dropped. The second review measured the old level-0 row and found it was a hole: it replaced a
written `6.62` turnaround with `..46`.

| Family | L1 | L2 | L3 |
|---|---|---|---|
| 0 snare build | `...2` | `.2.2` | `.222` |
| 1 kick and snare | `.1.2` | `.112` | `1132` |
| 2 hats and snare | `.4.2` | `.462` | `4462` |
| 3 kick then snare roll | `..12` | `.212` | `1222` |

- **Fills, not holes.** The written tails of the 172 fill bars carry a snare on step 12 in 83% of bars. Every
  family's L1 pattern adds hits on steps 13 and 15, between the written beats, and never touches step 12's
  snare.
  Measured over all 172 fill bars and all 4 families:

| | Written | **New, L1 / L2 / L3** |
|---|---|---|
| Mean hits on steps 12-15 | 2.66 | **4.24 / 4.99 / 5.53** |
| Step-12 snare kept (written in 83% of bars) | | **always**: the overlay never clears a bit |

  Before the family retry, an ending added nothing on steps 12-15 in 26 of 688 bar-family cases at L1 and in 8
  of 688 at L2 and L3. These are bars whose written tail already has those hits. With the retry it is 0 cases,
  and no written hit is removed in 0 of 11,008 cases (all fill bars, gens 1..32, ending and pickup roles).
  Pickups add 1.0 to 1.4 hits on average, and at least 1.
- **The limit on dense turnarounds.** Where the composer already wrote a full turnaround, the overlay can only
  add a sixteenth. On Last Ember `play` bar 3 (`6.62`, maxpop 2) the 11 fills of a 3-minute phase give 3
  different tails: `6462`, `6262` and `6162`. Levels collapse there, because the voice guard drops extra bits
  on the occupied steps. That is deliberate: the composer's fill is heard every time, with a different
  sixteenth on step 13 and different ranked additions on steps 0-11.
- **Weak-first, with three drummers (E9).** With the single first-revision table, the first added hit was the
  snare on step 15 in 83% of fill bars and the kick on step 10 in 14% (32 gens per bar). With the three tables,
  rotated by the bag every 4 generations, the most common first hit is the snare on 15 at 28%, then the kick on
  14 at 19% and the snare on 13 at 12%. A bar meets 5.2 different first hits over 32 gens instead of 1.6, and the
  most common first-two pair falls from 43% to 15% of cases.
- **Monotone.** Within one table (fixed `gen >> 2`), raising L adds hits in the same order. That is the Grids
  "monotone density" idea, and lowering L removes them in reverse.
- **Levels of the full endings.** `lvl = min(3, 1 + cov + min(2, ruler(k)))`. For a cov-0 rule the levels run
  1, 2, 1, 3, 1, 2, 1, 3. For cov 1 they run 2, 3, 2, 3, and for cov 2 they are always 3. Every level is
  reachable, and L3 comes every 4th full ending, not every 8th as before.

**Phrase gate (D9, E5).** The full ending plays on a window end that falls late in a 4-bar phrase. A window end
elsewhere gets a pickup added on steps 14-15. The table below was enumerated over `bar_count` 0..127 and every phase
offset (every loop start), for every shipped fill rule with its section's bar count, plus the proposed rules
(my script; bars counted from 0).
"Today" plays the stock ending on every window end.

| Rule (loop bars) | Carts | Windows per 128 bars | Full endings per 128 bars, by offset (rev 1 loop gate) | Loop bars | Levels in order | First L3 (bar) |
|---|---|---|---|---|---|---|
| 4/1 (4) | mosskeep `depths`, sunward `clash`, tidewatch `depths`, updraft `main` and `crown`; proposed `tempest` | 25 | 6-7 (6-7) | 3 | 1 2 1 3 1 2 | 64-79 |
| 4/1 (8) | cinder_run `main` and `vault`, ember_pong `main` and `clutch`, steamworks `workshop` | 25 | 6-7 (3-4) | 3, 7 | 1 2 1 3 1 2 | 64-79 |
| 4/2 (4) | ember_pinball, Last Ember `play` today, mosskeep `boss`, ridge_run (3), sunward `peril`, tidewatch `danger` | 21 | 10-11 (10-11) | 2, 3 | 2 3 2 3 ... | 17-23 |
| 4/2 (8) | blaze_maze `main` and `solar`, steamworks `sandbox` | 21 | 10-11 (5-6) | 2, 3, 6, 7 | 2 3 2 3 ... | 17-23 |
| 5/1 (4) | Last Ember `storm` today | 21 | 10-11 (10-11) | 2, 3 | 1 2 1 3 ... | 41-47 |
| 6/2 (8) | blaze_maze `main`, mosskeep `main` | 16 | **16 at offsets 0 and 4, 0 at the other 6** (16 at offset 0 only) | 3, 7 | 2 3 2 3 ... | 15, or never |
| 10/2 (8) | Last Ember `title` today | 10 | 10 at offsets 0 and 4, 0 otherwise (5-6 at bars 4-7) | 3, 7 | 1 2 1 3 ... | 47, or never |
| 7/1 (4), proposed | Last Ember `play`, `storm` | 16 | 16 at offset 0 (both start at `bar_count` 0 and are never re-entered) | 3 | 1 2 1 3 ... | 31 |
| 6/2 (8), proposed | Last Ember `title` | 16 | 16 at offset 0 (a tune, never re-entered) | 7 | 2 3 2 3 ... | 15 |
| 3/2 (4), proposed | tier-4 override | 25 | 6-7 | 3 | 2 3 2 3 ... | 24-39 |
| 2/1 (2) | market star_hopper | 42 | 21 (21-22) | 1 | 2 3 2 3 ... | 8-11 |

- **8-bar loops** now fire at bar 3 as well as bar 7. The 4/1 and 4/2 rules on 8 bars get twice as many full
  endings as with the rev-1 loop gate, all on a phrase end.
- **The limit when the cycle is a multiple of the phrase (E5).** With `gp == ph`, every window ends on the same
  phrase bar, and which bar that is depends on where the section was entered. blaze_maze `maze` and mosskeep
  `explore` re-enter `main` with `music_section("main", ...)` at an arbitrary `bar_count`. After a re-entry
  their 6/2 fill rules play a full ending on every window at 2 of the 8 offsets (window end on bar 3 or 7). At
  the other 6 offsets they play pickups only. Today they play the stock ending on every window, at whatever loop
  bar the offset gives. The gate cannot fix this without breaking the "phrase end only" rule, so it is stated
  here and put to the user (question 6). The fix in the cart text is `every 4 for 2` (cycle 6). It fires on
  bars 2-3 or 6-7 in 1 window of 2 at every offset.
- **The proposed Last Ember rules are safe for that reason.** `play`, `title` and the storm `main` start at
  `bar_count` 0 and are never re-entered. `sync_storm_audio` only ever switches `main` to `tempest`.
- **What a shipped `every 4 for 1` cart hears in 128 bars** (simulated with the new code): mosskeep `depths` (4
  bars) and cinder_run `main` (8 bars), offsets 0 and 1.
  - **Full endings.** 6-7, at levels 1, 2, 1, 3, 1, 2(, 1). Each averages 6.0-6.2 hits on steps 12-15, against
    4.0-4.5 written on those bars.
  - **Pickups.** The other 18-19 windows get a pickup that adds 1.2-1.4 hits on steps 14-15 and removes nothing.
  - **Ranked additions.** Every varied bar also gains 1-2 hits on steps 0-11.
  - **Today.** 25 stock endings, which replace steps 12-15, on any loop bar.
- **Scramble on drums.** Today's cell permutation, plus the ranked additions at L >= 2.
- **Drift on drums.** The ranking uses a key without `gen` (`vary_mix_seed(seed, 3, 0, 12)`) and one fixed table
  (`PRI[vary_bag_op(seed, 3, 1, 3)]`). The legal
  additions of the written bar, in rank order, are computed once before the replay. Generation g toggles the
  addition ranked `(g-1) mod 6`, so 6 generations add, the next 6 remove: a slow breathing of density rather
  than random bit flips. Gen g is still gen g-1 plus one toggle, so the replay stays valid.
- **Cost.** 48 draws plus at most 4 scans of 48 cells and at most 4 ending tries of 4 steps, about 400-600
  operations. Tables: `W` (16 bytes), `PRI` (144 bytes), `ENDING` (48 bytes).
- The voice guard (`maxpop`) is my proposal. Whether it keeps music at 5 or fewer voices must be checked with
  `audio_test.cjs --voices` (section 8).

### 5.5 Ornament, fill and drift on the lead and bass (R5)

**Ornament (lead).**
- **Slots.** Steps not on a beat (`s % 4 != 0`) that hold `.` while a note sounds. The most recent non-`.`
  character before the slot must be a note, not `-`, so a `.` after a rest is not a slot. Today's code (line 377)
  also counts that case. On a CADENCE bar, steps 12-14 are not slots, and step 15 is a slot only when `t`
  exists. Rests are never filled. Written notes are never changed, so the skeleton is kept.
- **Count.** `A = min(slots, {2, 3, 3, 4}[level])`, minus 1 on a CADENCE bar (never below 1). A SINGLE bar gets no
  reduction. On a CADENCE bar, slots in steps 12-15 are skipped except an ANTICIPATION on step 15. Today each slot
  is added with probability 0.48, capped at 4. On Last Ember `play` bar 0 (9 slots) that averages about 3.6
  notes (my binomial calculation). So L0-L2 are deliberately **sparser** than today, with typed notes instead.
  If the review finds them too sparse, use {3, 3, 4, 4}.
- **Draws, in this order, all from `rng_b`.** These are all fixed by the context, so both twins draw the same
  number of values.
  1. `oct = rng_b.range(4)` and `bs = rng_b.range(2) ? 8 : 12`, always drawn. They are used only at L3: today's
     octave leap on step `bs`, when `oct == 0`.
  2. A slot draws without replacement. For `j < A`: `k = rng_b.range(remaining)`, take `pool[k]`, then move the
     last pool entry into its place.
  3. The chosen slots are sorted ascending, and each gets one type draw `rng_b.next()`, used modulo the
     allowed weight total.
- **Pitch.** For each chosen slot:
  - `cur` is the sounding note, either the written note or a note already added.
  - `nxt` is the next onset, or `t`.
  - Collect the allowed types:
    - PASSING, if `|nxt - cur| == 2` degrees: the note between them.
    - NEIGHBOUR: one scale step from `cur` (`vary_scale_step`), upward when `nxt < cur`, otherwise downward.
      There is no extra draw.
    - ANTICIPATION, if the next step is a strong step with an onset, or the slot is step 15 and `t` exists:
      the next onset's pitch.
    - ESCAPE, if `|nxt - cur| == 1`: a step away from `nxt`, which then leaps back to it.
    - OCTAVE, only if `level >= 2` and `cur`'s run is 4 or more steps, and `cur + 7 <= 14`.
  - Draw a type with weights `{PASS 6, NEIGH 4, ANTIC 5, ESC 2, OCT 1}` (5 bytes) over the allowed types, in
    that order, then realise its pitch. Snap the pitch to the mode mask, keeping the type's direction. On a
    CADENCE bar, slot 15 is always ANTICIPATION of `t` (its type draw is still made).
  - `nxt` is the next written onset after the slot in this bar. If there is none, it is `t` (on any role,
    because the seam target is only an anticipation here), or undefined. PASSING and ESCAPE need `nxt`.
- **Octave leaps.** Today's 25% octave leap on step 8 or 12 is kept only at `level == 3`.
- **Effect.** Long notes split into idiomatic figures instead of random neighbours. "The current note" is now the
  last sounding note, which fixes today's habit of anchoring to the last *written* note.

**Fill (lead).** Deterministic, with no draw:
- `s0` is the last onset before step 10, `dir = sign(t - s0)`, or -1 if they are equal (approach from above).
- On CADENCE and SINGLE bars, steps 10, 12, 14 and 15 become `t - 4*dir`, `t - 3*dir`, `t - 2*dir` and
  `t - dir`. Each is clamped to 0..14 and snapped to the mode in direction `dir` (`vary_snap_scale`). Steps 11
  and 13 become `.`. The run therefore ends one scale step from `t`, on its near side.
- On STATEMENT and ANSWER bars, only steps 14 and 15 change (`t - 2*dir`, `t - dir`).
- When `t` is missing, the chord root nearest `s0` replaces it.
- Steps 0-9 are untouched, so the skeleton there is kept.

**Fill (bass).** The 3 fixed patterns become a choice among the walk, a turnaround and an approach note. The
approach note goes on step 14 or 15, a fifth or octave leading into the next chord's `r`. The choice is made by
the shuffle bag.

**Drift.** Drift does **not** use the walk: one walk per replayed generation would cost up to 32 walks per bar.
Compute these **once, before** the `g = 1..steps` replay loop, never inside it:
- the skeleton
- `mean`
- the up, down and repeat counts of the written lead (Wolinski's "Mountain")

Then generation g changes as follows. Its RNG is `VaryRng(vary_mix_seed(seed, lane, g, bar))`, as today, and it
always makes 5 draws in this order: `k = range(max(1, m))`, `dir = next()`, `ins = range(4)`,
`st = 1 + range(15)`, `idir = range(2)`.
- It touches beat cell `(g-1) % 4` (least recently changed, as in *Mini Metro*), instead of a random cell. The
  onset moved is the `k`-th of the `m` onsets in that cell. If the cell has none, nothing moves.
- **Direction.** It is drawn from `dir`, with weights from the up, down and repeat counts of the whole written
  row. The weight toward `mean` doubles when the note sits more than 3 degrees from it, and a repeat means no
  move. When `up + down + rep < 2`, today's coin flip (`dir & 1`) is kept.
- Strong-step notes stay within 2 degrees of their written pitch. A move that would break this is dropped.
- **Insertion and deletion** (`ins == 0`, and `st` not a beat):
  - If `st` holds `.` and the bar has fewer than `onsets(orig) + 3` onsets, insert one scale step from the
    previous onset, in direction `idir`.
  - If `st` holds `.` and the bar is at that cap, delete the weakest non-skeleton onset instead.
  - If `st` holds a note that is not in the skeleton and the bar has more than 2 onsets, delete it. Today's
    code deletes any note there.
- Optional (R5, listening-gated): `mean` is offset by the stateless 1/f value of 3.3, clamped to ±2 degrees, so
  long drifts wander slowly instead of returning to the same centre.

The replay structure stays as it is: gen g replays mutations 1..steps(g). Only the wrap changes:

```
steps(gen) = p < 32 ? p + 1 : 63 - p,   where p = (gen - 1) % 62     // 1..32, then 31..2, then 1.. again
```

Today `steps` jumps from 32 at gen 32 to 1 at gen 33, so the bar snaps back to one mutation from the written
bar in the middle of a long run. Last Ember's storm bass (5/2) reaches gen 33 at `bar_count` 229, which is
about 76 bars into tier 4 by the estimate in 6.1. With the ping-pong wrap, gen 33 replays 31 mutations and gen
34 replays 30. Neighbouring generations always differ by at most one mutation, and the cost bound (at most 32
replays) is unchanged.

### 5.6 How the existing levers act on the generator

| Lever (existing) | Effect under these designs |
|---|---|
| `vary ... every X for Y` (text) or `music_vary(lane, X, Y, ...)` (cart) | Y sets the phrase-plan length (1 = single; 2 = statement and cadence; 3 or more = statement, answers, cadence). The varied share Y/(X+Y) sets `cov`: 0 under 1/4, 1 from 1/4, 2 from 1/2; `for 0` is 2. A cart raises intensity by varying a larger share of the cycle, and can keep the cycle length (and so the coprime layout) by moving bars from X to Y. |
| `mode M` / `music_vary` mode | chooses the operator family, as today |
| `seed S` / `music_vary` seed | a new seed gives new treatments, bags, drum rankings and ending families, with the same character. **It is not new material.** For a lead bar the set of possible outputs does not depend on the seed: the seed only picks among them. Rotating it in a long session redraws from the same set (6.2 measures what tier 4 actually offers). |
| `gen` (time inside one tune) | the ruler sets depth: most windows light, every 2nd bolder, every 4th and 8th boldest, shifted up by `cov`. It keeps growing across `music_section` switches, because `bar_count` does not reset. |
| `section` and `order` | the skeleton, `hist`, `mean` and `t` come from the active section's rows, so `tempest` gets its own vocabulary. A section may write its own `chords` row, which changes every chord mask and chord tone the generator uses. The phrase gate for drum endings uses the active section's bar count. This is the strongest existing lever for new material in a long session (`surge`, 6.2). |
| `music_transpose(semi, mode)` | `semi` moves the whole tune in pitch; the generator does not see it. `mode` (0..7, or -1 for the section's own) remaps the masks and the chord tones, as today. A per-band key rotation is the cheapest audible change for a long session (6.3). It acts at once and invalidates the bar, so it can land mid-bar. |
| `music_tempo`, `music_lane`, `music_duck` | no effect on content (by design: no hidden coupling) |

### 5.7 Worked bars (reference vectors)

These come from my second Python reimplementation of the pseudo-code above, with the real `VaryRng`. They are
**candidate** test vectors. At stage S1 the C++ implementation must reproduce them. Otherwise the pseudo-code must
be corrected and the vector regenerated, before either twin pins them. Each row that pins a reading the second
review found ambiguous says which wrong reading it rejects.

| Mode | Written bar and context | Output |
|---|---|---|
| scramble REPITCH (lead) | Last Ember `tempest` bar 0 `7.9.b..9c.b.9.7.`, phrygian, chord 0, seed 3331, gen 1, loop bar 0, L1, STATEMENT (proposed rule 6/3). `d1` opens step 12; pinned 0, 4, 8; lo..hi 5..14; maxleap 3; t -1 (no seam on a STATEMENT bar); p0 2 | `7.8.b..ac.d.b.a.` (step 12 moved 9 to b, a chord tone within 2) |
| scramble REPITCH (lead), CADENCE | `tempest` bar 2 `9.b.a..8b.9.7.4.`, chord 5, seed 3331, gen 1, L1, CADENCE. Opens step 12; t 8 (bar 3 starts on 8); maxleap 3; p0 4 | `9.8.a..9b.a.7.a.` (last onset 4 to a, within 2 of t) |
| scramble REPITCH (lead) | tidewatch `danger` bar 0 `0.1.3.4.7.4.3.1.`, phrygian, chord 0, seed 7411, gen 1, loop bar 0, L1, STATEMENT (rule 4/2). Opens step 12; lo..hi 0..9; maxleap 3; p0 1 | `0.0.3.4.7.6.4.1.` |
| scramble SHIFT (lead) | `tempest` bar 0, seed 3331, gen 1, L3: `d0 & 1` = 1, so SHIFT; rotated `c.b.9.7.7.9.b..9`, then REPITCH at L1 strength | `c.b.9.7.7.9.9..a` |
| scramble, `hist` reading | ember_pong `clutch` bar 0 `0.1.3.4.7.6.4.3.`, phrygian, seed 6301, gen 1, L1, STATEMENT. `hist` over the whole row, across bar lines and rests (the specified reading) | `0.1.3.5.7.6.4.3.`. The per-bar reading (intervals inside each bar only) gives `0.1.3.5.7.6.4.5.` and fails this vector |
| motif, transpose +2 | Last Ember `storm` bar 0 `4.7.9..7b.9.7.4.`, phrygian, chord 0. Transformed `6.9.b..9d.b.9.6.`. Steps 0 and 8 had chord-tone sources (4, b) and land off the chord (6, d), so they move up (dir +1) to 7 and e. Steps 4 and 12 are kept | `7.9.b..9e.b.9.6.` (the peak rises to e; the first revision lost it) |
| motif, chord-rule direction | blaze_maze `maze` main bar 0 `0.2.4.2.7.6.4.--`, minor pentatonic, chord 0, transpose +2. On steps 0 and 8 the source is a chord tone and the transposed note is not; the search has chord tones on both sides, so the order decides | `4.4.7.4.b.9.7.--` (direction first: up). The down-first order of `vary_snap_chord` gives `2.4.7.4.9.9.7.--` and fails this vector. The other steps are equal under both |
| motif, drawn treatment | `storm` bar 0, seed 3307, gens 1-4, STATEMENT. Gen 1: slot 1, op 5 (retrograde inversion about the centre 7). Gen 2: op 2 (retrograde). Gen 3: op 3 (split transposition). Gen 4: op 4 (sequence, +1) | `b.7.5..37.5.7.a.`, `4.7.9..b7.9.7.4.`, `7.8.a..89.7.5.2.`, `4.7.9..75.8.a..8` |
| fill (lead), CADENCE | Last Ember `play` bar 1 `5...5.7.7...5.5.`, phrygian; s0 7, t 6, dir -1 (deterministic) | `5...5.7.7.a.9.87` |
| fill (lead), CADENCE | ember_pinball `multiball` bar 1 `7.9.a.c.a.9.7.4.`, minor; s0 10, t 12, dir +1 | `7.9.a.c.a.8.9.ab` |
| ornament (lead) | Last Ember `play` bar 0 `4.3...4.7..7....`, seed 2207, gen 1, L1, STATEMENT (band-1 rule 5/2), t 5. Slots 1, 3, 5, 7, 9, 10, 13, 14, 15; A 3; chosen 1, 5, 9; types NEIGHBOUR (5), NEIGHBOUR (2), NEIGHBOUR (6) | `453..24.76.7....` |
| ornament (lead), gen 2 | the same bar, gen 2: slots 1, 13 and 14 | `453...4.7..7.67.` |
| ornament (lead), CADENCE | `play` bar 1 `5...5.7.7...5.5.`, gen 1, L1, CADENCE, t 6. A = 3 - 1 = 2; slots 12-14 excluded | `54..5.7.7.6.5.5.` |
| drift (lead) | Last Ember `title` bar 0 `4.344.5.7.997.4.`, major, seed 1117 (no shipped rule drifts this lane; it is a reference bar only), gens 1-6 | `4.334.5.7.997.4.`, `4.334.6.7.997.4.`, `4.334.6.7.a97.4.`, `4.334.6.7.a97.3.`, `4.334...7.a97.3.`, `4.333...7.a97.3.` |
| drift (lead), wrap | the same bar, gens 32, 33 and 34 (steps 32, 31, 30) | `5.5256..76a89.1.`, `5.525...76a89.2.`, `5.525...76a89.2.` (gens 33 and 34 are equal because mutation 31 was a no-op) |
| fill (drums), full ending | Last Ember `play` drums bar 3 `5..534141.4.6.62`, seed 2221, proposed rule 7/1, gen 1: SINGLE, level 0, A = 1; table `vary_bag_op(2221, 3, 1, 3)` = 1 (T1), so the kick on 11 is added; the phrase gate fires (b = 3), k = 1, family 2, level 1 (`.4.2`): the hat goes on 13, and 15 already has its snare | `5..534141.416462` |
| drums ranking (A = 4) | `play` drums bar 0 `5..524141.4.6.4.`, seed 2221, gen 1, level forced to 3, a non-ending bar; table T1 | `5..524541.41625.` (snare 13, kick 14, kick 11, hat 6) |

For seed 2221, the families of the first 8 full `play` drum endings are 2, 0, 3, 1, 3, 0, 1, 2, at levels 1, 2,
1, 3, 1, 2, 1, 3.

**Still not pinned by a vector:** the bass walk, the bass fill, and drums drift. Their pseudo-code is unchanged
from the first revision, and I did not reimplement them.

---------------------------------------------------------------------------------------------------------------------

## 6. Last Ember

### 6.1 What a player hears today

Sources: the code map (7.1-7.3) and `hud_game.ember` lines 104-140 and 185-250.

- **Below 20,000 points (the `play` tune):**
  - The music does not react to distance or speed. Speed ramps from 384 to 768 sub-pixels per frame (+1 every 10
    frames, about 64 s), while `play` stays a fixed 4-bar loop of about 7.5 s.
  - Lead and bass are written for 8 bars, then varied for 4. They vary in lockstep, over one whole pass of the
    loop, every third pass.
  - The `arp` row is all rests, so that layer is silent.
- **`storm`:** every lane varies on the same 2 bars of every 6, so "written, written, written, written, all
  change, all change" is itself a loop.
- **`tempest` (tier 3 and above):** only the bass varies. The most intense music repeats its 4-bar lead every
  5.3 s.
- **After tier 4 (60,000 points) nothing changes.** `sync_storm_audio` sets only the section (`tempest` from
  tier 3), the transposition (+2 at tier 4) and slow-mo tempo. From then on the 4-bar `tempest` lead repeats
  unchanged for the rest of the run, and only the bass drifts.
- **How long each phase lasts** (my estimate from `constants.ember` and `update_play`, not a run). Score per
  frame is `heat * speed / 1024` (`g_sacc` adds `spd`, and each `4 * FP` = 1,024 adds `g_heat` points).
  Power-up pops add points, and magnet doubles them, so real phases are shorter. Slow-mo stretches both.

| Phase | Points | Length at heat 3 | Bars heard |
|---|---|---|---|
| `play`, speed ramp 384 to 768 | 0 to about 6,500 | 64 s | about 34 (1.87 s per bar, tps 7) |
| `play`, at top speed | to 20,000 | about 100 s more (about 164 s in all; about 460 s at heat 1) | about 88 in all (about 246 at heat 1) |
| tier 1, `storm` main | 20,000-30,000 | about 65 s | about 41 (1.6 s per bar, tps 6) |
| tier 2, `storm` main, +1 semitone | 30,000-45,000 | about 85 s | about 53 |
| tier 3, `tempest` | 45,000-60,000 | about 79 s | about 59 (1.33 s per bar, tps 5) |
| tier 4, `tempest`, +2 semitones | 60,000 on | open-ended | about 450 per 10 minutes |

  So a long session is spent at tier 4. Today's headline problem there is a 4-bar lead heard about 112 times in
  10 minutes.
- **Finding, not part of this design: tier-3 key carry-over.**
  - `music_scene` sets `g_storm_tr = 0` without calling `music_transpose(0, -1)`.
  - The +1 semitone from tier 2 therefore stays at tier 3, where the code means 0.
  - This comes from reading the source; the cart was not run.
  - The listening review should know about it. Whether to fix it is question 7 in section 10.

### 6.2 Tune text (no engine change, but a module rebuild)

The cycle lengths below are pairwise coprime per phase and are starting values for the listening review. Each
cycle is `X+Y`. The `//` notes are annotations for this report, not tune text, and `...` stands for the
unchanged lines.

```
tune title ...
vary lead  every 8 for 3 mode ornament seed 1103      // cycle 11 (was 8/4, cycle 12)
vary arp   every 5 for 2 mode drift    seed 1117      // cycle 7  (was 8/4, cycle 12: in lockstep with the lead)
vary drums every 6 for 2 mode fill     seed 1129      // cycle 8  (was 10/2, cycle 12): the fill lands on bar 7

tune play ...
arp    2...............|2...............|2...............|3...............      (was all '-')
vary lead  every 6 for 1 mode ornament seed 2207      // cycle 7; the driver moves it to 5/2, 4/3, 3/4, 2/5
vary bass  every 7 for 2 mode drift    seed 2213      // cycle 9
vary arp   every 3 for 2 mode drift    seed 2219      // cycle 5
vary drums every 7 for 1 mode fill     seed 2221      // cycle 8: loop bar 3 on every other pass

tune storm ...
vary lead  every 3 for 2 mode motif    seed 3307      // cycle 5 (tier 2: the driver makes it 2/3)
vary bass  every 5 for 2 mode drift    seed 3313      // cycle 7; tempest and surge inherit it
vary arp   every 7 for 2 mode drift    seed 3319      // cycle 9
vary drums every 7 for 1 mode fill     seed 3329      // cycle 8: storm starts at bar_count 0, so loop bar 3
section tempest ...
vary lead  every 6 for 3 mode scramble seed 3331      // new, cycle 9: never before stage S2 (see 9)
vary arp   every 9 for 2 mode drift    seed 3337      // new, cycle 11
vary drums every 4 for 1 mode fill     seed 3343      // new, cycle 5: rotates over the loop (full ending 1 in 4)
section surge tps 5 key E mode phrygian lead saw 6    // new, tier 4 only (6.3); a draft for the listening review
lead   b..a..9.b..c..e.|c..a..c.e..c..a.|d..c..a.8..a..c.|a..8..a.c..a..c.
arp    4...............|4...............|3...............|3...............
drums  1.4.3.4.1.4.3.4.|1.4.3.4.1.4.3.4.|1.4.3.4.1.4.3.44|1.4.3.4.1.413.62
chords 0361
vary lead  every 6 for 3 mode motif    seed 3347      // motif, not scramble: see below
vary arp   every 9 for 2 mode drift    seed 3353
vary drums every 4 for 1 mode fill     seed 3359
```

I checked this text, and the `title` text, with the real parser: `EP.Music.parseText` from
`web/console/music_kit.js`, under node 20. Both parse with no error, and `validate` returns no findings for
either. The core C++ parser was not run.

**The `surge` draft (E4).** It is written by hand for this cart, as the originality rule requires, and is a
proposal for the listening review. The user or the ROADMAP decides who composes the final version.
- **Its own chords**, `0361`: Em, Am, Dm and F in E phrygian (triads on degrees 0, 3, 6 and 1). The F to Em return at the loop is the phrygian
  cadence (bII to i). `tempest` uses `0156`, inherited from `main`.
- **Its own rhythm.** It uses tresillo-shaped cells (onsets on steps 0, 3, 6, 8, 11 and 14) where `tempest` runs
  eighths. The ear hears a different section, not a variation.
- **Its own lead line**, an arpeggio climb over each chord, with chord tones on steps 0 and 8. Bar 3 ends on `c`,
  which falls a half step to the `b` that opens bar 0.
- **Drums.** A four-on-the-floor kick with offbeat hats (`1.4.3.4`) in place of `tempest`'s backbeat, and a
  written turnaround in bar 3.
- **Why `motif`.** Under `scramble` the tresillo bars would be nearly frozen: the skeleton pins 4 of their 6
  onsets (steps 0 and 8, plus the 3-step notes on 3 and 11), which leaves 2 free notes. That is the forced-bar
  case of check 9. Motif's transforms (sequence, inversion, rotation) move the whole figure. Over gens 1-4, bar 0
  becomes `e..c..b.9..a..b.`, `b..a..9.a..9..8.`, `b..c..d.b..a..8.` and `c..b..a.c..d..e.` (my run, seed 3347).
- `surge` must write its own lead, arp and drums rows, or it would inherit `main`'s rows and rules.

**Cycles per phase.**
- `title`: lead 11, arp 7, drums 8.
- `play`: lead 7, bass 9, arp 5, drums 8.
- Storm tiers 1-2: lead 5, bass 7, arp 9, drums 8.
- `tempest` and `surge` at tier 3: lead 9, bass 7, arp 11, drums 5.
- At tier 4 the driver keeps the cycles: the lead stays at 9 (4/5, then 3/6) and the drums stay at 5 (3/2, then
  2/3).

**Drums (D9, E1, E5).**
- **`play` and `storm`** use a cycle of 8, so the full ending lands on loop bar 3 on every other pass (both
  tunes start at `bar_count` 0). The written turnaround (`6.62`) is heard on every pass. Every other pass it is
  embellished on step 13, so there is a fill every 15 s rather than every 7.5 s.
- **`title`** uses a cycle of 8 on its 8-bar loop. The full ending lands on bar 7, on the written `3.62`
  turnaround, on every pass.
- **`tempest`**: the loop restarts at the switch while `bar_count` continues, so a cycle of 4 would pin the fill
  to whichever loop bar the switch made it. A cycle of 5 rotates the fill over the loop. The phrase gate of 5.4
  plays the full ending 1 window in 4 (every 20 bars) at any phase, with pickups in between.

**Level per rule** (5.1 formula; gens 1..8):

| Tune, lane | Rule | Share | cov | L for gen 1..8 |
|---|---|---|---|---|
| `title` lead | 8/3 | 3/11 | 1 | 1 2 1 3 1 2 1 3 |
| `title` arp | 5/2 | 2/7 | 1 | 1 2 1 3 1 2 1 3 |
| `title` drums | 6/2 | 2/8 | 1 | 1 2 1 3 ...; full endings at levels 2 3 2 3 ... |
| `play` lead, band 0 / 1 / 2 / 3 / 4 | 6/1, 5/2, 4/3, 3/4, 2/5 | 1/7 ... 5/7 | 0, 1, 1, 2, 2 | 0 1 0 2 0 1 0 3 / 1 2 1 3 ... / 1 2 1 3 ... / 2 3 2 3 ... / 2 3 2 3 ... |
| `play` bass | 7/2 | 2/9 | 0 | 0 1 0 2 0 1 0 3 |
| `play` arp | 3/2 | 2/5 | 1 | 1 2 1 3 1 2 1 3 |
| `play` drums | 7/1 | 1/8 | 0 | 0 1 0 2 ...; full endings (every window aligned) at levels 1 2 1 3 ... |
| `storm` lead, tier 1 / tier 2 | 3/2, 2/3 | 2/5, 3/5 | 1, 2 | 1 2 1 3 ... / 2 3 2 3 ... |
| `storm` bass (also tempest, surge) | 5/2 | 2/7 | 1 | 1 2 1 3 1 2 1 3 |
| `storm` arp | 7/2 | 2/9 | 0 | 0 1 0 2 0 1 0 3 |
| `storm` drums | 7/1 | 1/8 | 0 | 0 1 0 2 ...; full endings at 1 2 1 3 ... |
| `tempest` lead, tier 3 / tier 4 / tier 4 after band 6 | 6/3, 4/5, 3/6 | 1/3, 5/9, 6/9 | 1, 2, 2 | 1 2 1 3 ... / 2 3 2 3 ... / 2 3 2 3 ... |
| `surge` lead (tier 4 only) | 4/5, then 3/6, mode motif | 5/9, 6/9 | 2 | 2 3 2 3 ... |
| `tempest`/`surge` arp | 9/2 | 2/11 | 0 | 0 1 0 2 0 1 0 3 |
| `tempest`/`surge` drums, tier 3 / tier 4 / after band 6 | 4/1, 3/2, 2/3 | 1/5, 2/5, 3/5 | 0, 1, 2 | full endings at 1 2 1 3 ... / 2 3 2 3 ... / 3 3 3 ... |

  `gen` keeps counting across `music_section` switches (`bar_count` does not reset), so the ruler continues
  through `tempest` and `surge`. A new tune name (`play` to `storm`) restarts it.

**What a player hears.** The proposed column uses the phase lengths of 6.1, which are estimates. The tier-4
rows come from a simulation of the driver over 450 bars (my reimplementation). It starts at `bar_count` 153, and
uses the scramble walk for `tempest` and the motif design for `surge`. It counts written and varied lead bars;
the valleys and the arp are not simulated.

| Phase | Today | Proposed |
|---|---|---|
| `title` (8-bar loop) | lead and arp vary on the same 4 bars of every 12, and the drum fill falls inside the same window | lead, arp and drums on cycles of 11, 7 and 8. A full drum ending on bar 7 of every pass |
| `play`, first 64 s (about 34 bars) | a fixed 4-bar loop; arp silent; lead and bass varied together on 4 bars of every 12; drum fill on 2 bars of every 6 | the arp fades in through 4 volume steps; the lead's varied share rises from 1 bar in 7 to 4 in 7, and its level from 0-1 to 2-3; bass 2 bars in 9 and arp 2 in 5, on different bars; a drum fill every 8 bars |
| a 3-minute `play` phase (about 90 bars) | the same loop throughout | About 12 lead windows (5 of 7 bars varied, L2-L3, after the ramp). About 10 bass windows and about 18 arp windows; no two lanes share a cycle. **11 drum fills**, all on loop bar 3, at levels 1, 2, 1, 3, 1, 2, 1, 3, 1, 2, 1. Each keeps the written `6.62` and adds a sixteenth on step 13, so the tails are `6462`, `6262` or `6162`. The varied bars also get 1-4 ranked hits on steps 0-11, from one of 3 tables that changes every 4 windows. None of the 11 is a hole |
| storm tiers 1-2 (about 2.5 min, about 94 bars) | all lanes vary on the same 2 bars of every 6 | coprime cycles; at tier 2 the lead varies 3 bars of every 5 at L2-L3 (motif: sequences that keep 68-90% of their beat notes), plus today's +1 semitone |
| tier 3 (about 79 s, about 59 bars) | lead unchanged (about 15 passes); bass drifts | lead scrambled 3 bars of every 9 at L1-L3: 45%, 61% and 79% of notes changed (measured on `tempest`). Steps 0 and 8 and the rhythm are kept, except in L3 SHIFT windows (half the L3 windows), which swap the bar's halves; arp drift; a full drum ending every 20 bars, pickups between |
| 10 minutes at tier 4 (about 450 bars), **without `surge`** | the same 4-bar lead about 112 times, at +2 semitones; only the bass drifts, and it snaps back to one mutation at gen 33 | The 4-bar `tempest` lead is still the only written lead. Its written bars account for 171 of the 450 bars, in 3 keys (+2, +4, +5, changing every 43 s). Each 32-bar band therefore plays each written bar about 3 times, in that band's key. The other 279 bars are varied. On average a varied bar changes 69% of its notes and 48% of its beat notes (SHIFT bars count fully), keeps its rhythm except in SHIFT windows, and keeps steps 0 and 8 except in SHIFT. 233 different lead bars are heard (248 counting the key). Every 43 s there is a 2-bar valley (4 bars every 4th band). After about 4.3 minutes the lead varies 6 bars of 9 instead of 5, and the drums move to cov 2 (full endings at level 3). There is nothing new after that: from minute 4.3 on, the texture is constant apart from the key rotation and the valleys |
| 10 minutes at tier 4, **with `surge`** | | Bands alternate `tempest` (scramble) and `surge` (motif), on a 2-band section cycle against a 3-band key cycle. The same (section, key) pair returns every 6 bands, about 4.3 minutes. 192 different lead bars are heard (242 counting the key): fewer than without `surge`. Motif applies one transform to a whole window, and a transform has fewer outcomes than a per-note walk. On average a varied bar changes 76% of its notes and 57% of its beat notes. They come from two written leads over two chord rows, and the harmony changes every 43 s. The same escalation happens after band 6 |

- **The user's "scramble".** The `tempest` lead rule is how it reaches this cart. No Last Ember tune uses
  scramble today. The rule ships only once S2 has landed (in the recommended order S6a comes after S2; in the
  alternative order it is added at S2), so this cart never gets today's pitch shuffle.
- **`tempest` bass.** It inherits main's bass rule, because `tempest` does not write a bass row.
- **What this step changes by itself:**
  - Before R1-R5 land: lockstep is gone, the arp layer and the driver work, and `tempest` varies its arp and
    drums.
  - After R1-R5 land: every rule above gets the better operators with no further cart change. Stage order in 9
    keeps the `play` lead and the tier-4 drums away from today's generators.

### 6.3 Cart driver: growth with speed, distance and tier

The driver uses existing natives only. It is called from `update_play` every tick, next to `sync_storm_audio`.
The code below is a sketch, not checked against the Ember compiler. In particular, `min` and
`g_dist_since_cap`, a distance counter started when the speed reaches its cap, are placeholders.

```
global g_mus_band: i64 = -1;      // last play band applied; -1 = apply on the next call
global g_mus_tier: i64 = -1;      // last storm tier applied
global g_mus_t4: i64 = 0;         // ticks played at tier 4 (counted here, in update_play, so pauses are excluded)
global g_mus_t4band: i64 = -1;    // last tier-4 band applied; sync_storm_audio reads it for the key
const MUS_ARP_VOL:    i64[5] = [0, 4, 8, 12, 15];  // 4 * lv / 15: arp volumes 0, 1, 2, 3, 4 (base volume 4)
const MUS_LEAD_EVERY: i64[5] = [6, 5, 4, 3, 2];    // every + for = 7 in every band: the cycle stays 7,
const MUS_LEAD_FOR:   i64[5] = [1, 2, 3, 4, 5];    //   share 1/7 .. 5/7, so cov (and L) steps 0, 1, 1, 2, 2
const MUS_LEAD_MS:    i64 = 17666;                 // ((2207 + 1) << 3) | 2: seed 2207, mode 2 (ornament)
const MUS_STORM_MS:   i64 = 26465;                 // ((3307 + 1) << 3) | 1: seed 3307, mode 1 (motif)
const MUS_DIST_BAND:  i64 = ...;                   // distance per band after full speed: set by ear
const MUS_T4_BAND:    i64 = 2560;                  // 32 bars at tps 5 (80 ticks per bar), about 43 s
const MUS_T4_TR:      i64[3] = [2, 4, 5];          // tier-4 key per band, in semitones (today: always 2)

fn music_band() -> i64 {                           // game state only: no rnd(), no music return values
    let b: i64 = ((g_speed - SPEED_START) * 4) / (SPEED_CAP - SPEED_START + 1);   // 0..3 over the ramp
    if (b >= 3) { b = 3 + min(1, g_dist_since_cap / MUS_DIST_BAND); }            // or any other distance rule
    return b;
}
fn play_band() {
    let b: i64 = music_band();
    if (b == g_mus_band) { return; }               // natives only on change
    g_mus_band = b;
    music_lane(2, MUS_ARP_VOL[b]);                 // vertical layering
    music_vary(0, MUS_LEAD_EVERY[b], MUS_LEAD_FOR[b], MUS_LEAD_MS);
}
fn storm_band() {
    if (g_tier != g_mus_tier) {
        g_mus_tier = g_tier;
        g_mus_t4 = 0; g_mus_t4band = -1;
        if (g_tier == 2) { music_vary(0, 2, 3, MUS_STORM_MS); }   // lead share 2/5 -> 3/5, cycle still 5
        else { music_vary(0, -1, 0, 0); }          // clear: tiers 1, 3 use the section's own text rule
        music_vary(3, -1, 0, 0);
    }
    if (g_tier < 4) { return; }
    let k: i64 = g_mus_t4 / MUS_T4_BAND;
    let into: i64 = g_mus_t4 - k * MUS_T4_BAND;
    g_mus_t4 += 1;
    if (k != g_mus_t4band) {
        g_mus_t4band = k;
        let surge: i64 = k % 2;                        // with surge: odd bands; without: always 0
        if (surge == 1) { music_section("surge", 1); } else { music_section("tempest", 1); }
        let lead_ms: i64 = surge == 1 ? (3348 + k) * 8 + 1 // seed 3347 + k, mode 1 (motif) on surge
                                      : (3332 + k) * 8;    // seed 3331 + k, mode 0 (scramble) on tempest
        let drum_ms: i64 = (3344 + k) * 8 + 3;         // seed 3343 + k, mode 3 (fill)
        let esc: i64 = k >= 6 ? 1 : 0;                 // one escalation, after 6 bands (about 4.3 min)
        music_vary(0, 4 - esc, 5 + esc, lead_ms);      // cycle 9: share 5/9, then 6/9 (cov 2 either way).
                                                       //   On tempest bands this is scramble: never before S2.
                                                       //   Alternative order only (S6a before S2): on tempest
                                                       //   bands call music_vary(0, -1, 0, 0) instead, or the
                                                       //   surge band's motif override stays on the lead
        music_vary(3, 3 - esc, 2 + esc, drum_ms);      // cycle 5: share 2/5 (cov 1), then 3/5 (cov 2)
        music_lane(2, 0); music_lane(3, 8);            // relax valley: arp out, drums softer
    }
    let valley: i64 = (k % 4 == 0) ? 320 : 160;       // 4 bars every 4th band, else 2 bars
    if (into == valley) { music_lane(2, 15); music_lane(3, 15); }
}
fn sync_play_audio() {                             // call BEFORE sync_storm_audio in update_play
    if (g_mode != M_PLAY) { return; }
    if (g_tier == 0) { play_band(); } else { storm_band(); }
}

// in sync_storm_audio (hud_game.ember), which owns music_transpose through g_storm_tr:
//     let want_tr: i64 = g_tier >= 4 ? MUS_T4_TR[max(0, g_mus_t4band) % 3] : (today's value for the tier);
//     if (want_tr != g_storm_tr) { g_storm_tr = want_tr; music_transpose(want_tr, -1); }
```

- **Order and ownership.** `sync_storm_audio` already owns `music_transpose` and remembers the value in
  `g_storm_tr`. The key rotation therefore goes into that function, as one more input to the value it already
  computes. It is not a second caller. `storm_band` runs first in the tick, so the band index is current when the
  key is chosen.
- **The key change is not quantized.** `music_transpose` acts at once and invalidates the bar, so a new key can
  start mid-bar. The quantized `music_section` switch lands on the next bar edge, up to a bar later. Two ways to
  align them, both untested: delay the transpose by `into >= 80` ticks (one bar at tps 5) so it follows the
  section switch, or accept the jump. It happens once every 43 s, and the listening review decides.

Re-applying after a scene change:
- `music_scene()` sets `g_mus_band = -1` and `g_mus_tier = -1`, and calls `play_band()` **right after
  `tune_play()`** (or `storm_band()` right after `sync_storm_audio()`). That way no step plays at the wrong arp
  volume. A `music()` call with a new name (`play` to `storm`) resets lane volumes and every override
  (`mu_reset_dyn`). A same-name call with the same content (every tier change calls `tune_storm()`) keeps them,
  so `storm_band` clears the lead and drums overrides itself on each tier change.
- Overrides are per lane, not per section. That is why the tier-2 lead override is cleared at tier 3, where
  `tempest`'s own text rule must take over, and why the tier-4 overrides cover both `tempest` and `surge`.
- `@on_reload` already calls `music_scene()`. At tier 4 a reload restarts the band count, which is acceptable.
- Slow-mo stretches bars, so a valley measured in ticks is shorter than 2 bars during slow-mo. Accept that, or
  count only ticks with `g_slow == 0`.

How the parts work:
- **Layering** (Pulse and Elias) is the most audible part. The written arp starts silent and reaches its full
  level (4) in band 4. With the old `[0, 4, 8, 11, 13]` the volumes would have been 0, 1, 2, 2, 3: two bands
  identical and never full.
- **Coverage, and with it the level.** In `play`, moving from 6/1 to 2/5 keeps the lead's 7-bar cycle, raises
  the varied share from 1 in 7 to 5 in 7, and steps `cov` 0, 1, 1, 2, 2, so L rises with speed and distance
  (table in 6.2). At tier 2 the storm lead goes from `cov` 1 to 2. At tier 4 the lead is at `cov` 2 throughout.
- **The endless part (tier 4), honestly.** Long runs are spent at tier 4, and the generator alone cannot keep a
  4-bar lead fresh there: 6.2 measures what it offers. Four existing levers do the work:
  - **The key rotation** (`music_transpose`, +2, +4, +5 by band). It is the cheapest audible change, and the one
    LSDJ users make with a transpose per chain step.
  - **The second written section with its own chords** (`surge`). It is the only lever that adds new written
    material. The switch is quantized, so it lands on a bar edge, and the loop restarts there.
  - **The relax valley** at each band start: arp out and drums softer for 2 bars, or 4 bars every 4th band.
    That is Left 4 Dead's build, peak, relax cycle applied to music. It is an inference from Booth 2009, not
    something Booth measured.
  - **One escalation after 6 bands.** The lead goes from 5/9 to 6/9 varied, and the drums from cov 1 to cov 2.
  - The seed rotation per band only picks a different draw from the same set of outputs (5.6). It costs nothing
    and stays in, but it is not counted as new material.
  - After about 4.3 minutes nothing new arrives except the key and section cycle, which repeats every 6 bands.
    Making tier 4 truly endless needs more written material (a third section, or a lead the driver swaps), and
    that is a composition decision (question 3).
- **The second section is a recommendation, not an option.** Its gate is a listening test: 10 minutes at tier 4
  with and without `surge`, rated with the 8.2 rubric (question 3 in section 10). Without `surge`, the
  `tempest` lead's written bars are 171 of 450 bars, and the varied bars all come from the same 4-bar source. If
  the test fails, the key rotation, valleys and escalation stay, and `surge` is dropped.
- **Not recommended: more tempo steps.** tps steps are coarse (+17%), and `music_tempo` is already owned by
  slow-mo. Schabert et al. (CHI PLAY '23 EA, n = 32) found that "constant music tempo causes lower perceived
  stress as opposed to increasing and decreasing music tempo", with no significant effect on performance. Last
  Ember already steps tempo at the storm tiers; adding more steps is not supported by that study.

**Optional, for the storm:**
- A 1-bar quantized cue on `storm_rises()` (`music_cue(text, 1)`).
- A relax valley inside tiers 1-3 too, after about 30-45 s in one tier, driven by the cart's own tick count,
  never `rnd()`.

### 6.4 What must not change

**The `< 20,000` parity.** `console/tests/last_ember_storm_test.cjs` replays a bot on
`fixtures/last_ember_before_storm.ember` and on the current bundle. On every tick below 20,000 points it compares
the framebuffer FNV and a fixed list of traced globals (`last_ember_bots/harness.cjs`): mode, t, py, vy,
ground, flared, heat, inv, speed, dist, next, kindle_next, score, paused, frame and the power-up fields. The music
driver keeps this parity only if all of these hold:
- No `rnd()` call: it would shift hazard spawns.
- No write to any traced global, and no change to game logic.
- New globals of its own are fine. Music natives draw nothing.

**Unit equality with the muted copy.**
- `music_kit_test.cjs shipped_carts` (around line 1883) and the headless `sec_music` require the cart's units per
  tick to equal those of a copy whose tune texts are renamed `tunx`, so no tune ever plays.
- In that copy `music_pos()` returns -1 (`n_music_pos`, `on == false`), and `music()` returns 0.
- **Any branch on a music return value runs different code in the two copies and fails the check.** So the
  driver must not detect bar edges with `music_pos()`, as one research note suggested.
- Bands come from game state only. A band change may land mid-bar. `music_lane` acts at once. `music_vary`
  regenerates the current bar for its remaining steps. That happens about 5 times in `play`, once per storm
  tier, and once per tier-4 band (every 43 s), which is acceptable. The driver never calls a native every tick,
  so it never forces the once-per-step refresh of section 2.
- If an exact bar edge matters, the cart can count its own ticks since `tune_play()`. There is no tempo override
  below the storm, so a bar is 112 ticks; pauses must be excluded.

**Call shape.** The bare-copy test strips music calls with a regex (`music_kit_test.cjs` line 676) that allows
only one level of nested parentheses. A call such as `music_vary(0, e, f, ((2207 + 1) << 3) | 2)` survives the
strip (checked with node), and the test's `kase === 2` assertion then fails. That is why 6.3 uses the
precomputed constant `MUS_LEAD_MS`.

**Pins and checks.**
- **`PIN_GAME_MUSIC std@1/2/4` will change.** Any change to the `play` text or `play` lane volumes changes the
  audio node calls of the `std` run. Re-pin it on purpose after the listening review, with `--print-pins`.
- **The web modules are rebuilt.** `tools/console_inputs_hash.sh` hashes the bundled carts
  (`console/carts/*.ember`), and `tools/bundle_carts.cjs` regenerates `console/carts/last_ember.ember` from the
  part files. So any Last Ember text change forces a module rebuild and a re-stamp of
  `console/web_module_inputs.txt`. Those are the files PR #57 (Romi's Castle) rewrites (section 9).
- **Run these too:**
  - `console_abi_test.cjs` (framebuffer `last_ember@600/1800/3600`)
  - `last_ember_storm_test.cjs`
  - headless `sec_music`
  - `music_kit_test.cjs shipped_carts` (core against model, tick by tick)
  - `tools/bundle_carts.cjs --check`
  - the local voice gate (`scenes.txt`, then `audio_test.cjs --voices`), because a filled arp lane and denser
    drums add voices
  - `music_bench.cjs` case d, by hand, to re-measure the with-music delta

**Coverage gap.** No automated run reaches `play`'s lead or bass windows, or any `storm` or `tempest` music
(map 7.3). Stage 0 adds a scripted `music_model.cjs` scenario for that (section 8).

---------------------------------------------------------------------------------------------------------------------

## 7. The Music tool (`generate`, `reroll` in `web/console/music_kit.js`)

The tool's generator runs in the page at authoring time and is JS only. It has no C++ twin, so it can afford
heavier search.

**Versioning.**
- Bump `GEN` to 2 and dispatch on the parsed `tune.gen`. Blocks stamped `gen=1` keep re-rolling the old way, so
  an author's saved seeds stay reproducible. New tunes get `gen=2`.
- The existing golden and preset hashes stay valid for gen 1. Add pins for gen 2.

**Lead (`buildLead`).**
- Replace the uniform `IVS` draw with the R2 walk weights: proximity, reversal after a leap, and tessitura. There
  is no `hist` term, because the tune does not exist yet. It could use a small hand-written mood bias instead.
- Optionally drive the motif's register across the 4 or 8 bars with the stateless 1/f source of 3.3, so a
  generated tune's contour wanders over the whole piece instead of resetting per motif.
- Add a contour plan per motif: arch, descent or ascent, chosen per mood.
- Add a phrase plan with a half cadence, ending on degree 4 or a chord tone of the dominant, at the end of bar 2
  of 4. Keep the full cadence at the end, as now.
- The plan is the A B A C grammar the tool already has; the cadences make its phrases audible.

**Reroll as search (E11).** The R3 scores of 5.2 (`leapx`, `breaks`) compare a candidate with a *written* bar.
A fresh reroll has no written bar, so it needs a reference-free score. A prototype, measured with the real
`generate` (bars 4, seed 1) and 16 rerolls per tune (seeds 0..15), lowest score wins, ties to the lowest seed:

```
score(lead) =  4 * |leap rate - target[mood]|, rounded     // leaps of 3+ degrees per interval;
                                                            //   target {calm 0.5, tense 1.0, upbeat 1.0, wistful 0.75}
            +  1 per 2-bar phrase whose contour is not an arch (peak strictly inside the phrase)
            +  2 if the last onset is not the tonic (degree 0 or 7)
            +  1 if bar 2 does not end on degree 4, 1 or 6 (mod 7): a half cadence
            +  1 per run of 3 or more repeated pitches
```

| Mood (mode, chords) | Before (written or roll 0) | Score | After (best of 16) | Score |
|---|---|---|---|---|
| calm (0, `0534`) | `4.......7.9.....\|5...5...5.....5.\|3.......5.7.....\|4...4...1.....0.` | 5 | roll 4: `4.....3.4.......\|5.......5.5.....\|3.....2.3.......\|4.......1.0.....` | 3 |
| tense (2) | Last Ember `play` lead | 3 | roll 1: `7..5..4.2...0...\|5...5.6.5...5.2.\|6..4..3.1...1...\|8...8.7.8...6.7.` | 2 |
| upbeat (0) | Last Ember `title` lead | 8 | roll 1: `76.44.3.23.54.4.\|6.5.434.4.5.674.\|54.22.1.01.32.2.\|7.6.565.7.7.577.` | 3 |
| wistful (5) | roll 0 | 2 | roll 0 (already the best) | 2 |

- **What this shows.** The score is cheap, deterministic and separates candidates: the best of 16 scored 1-5
  points lower in three of four moods.
- **What it does not show.** That the winners sound better. The `title` lead scores 8 mostly because the score
  counts its written repeated-note figure as a defect, which is a deliberate idiom there. The weights are my
  guesses, and the rubric of 8.2 must judge them before they ship. It is a **prototype**.
- K = 16 runs in milliseconds in JS, and the tool has no tick budget. That is where best-of-K belongs: the
  console measurement in 5.2 (on the first revision's walk) showed a small gain for its cost.
- A "reroll but stay close" variant keeps the reference-based terms. It scores against the current row with the
  interval 3-gram overlap `I3` (Luo et al.'s best-rated measure) as a band, plus `leapx` and `breaks`. MorpheuS
  and SCG-style guided search fit the same way: offline, with a seeded RNG and a fixed iteration count.

**Drums and bass.**
- `buildDrums` already uses the Euclidean hat form. Add the R4 ranked map so that mood intensity maps to density
  monotonically.
- `buildBass` gains R5's approach note into each chord change.

**Vary Rules tab.**
- Show each rule's window plan (S, A, C per bar) and its cycle length.
- Add a "suggest cycles" helper that proposes pairwise coprime `every/for` values for the lanes and writes plain
  `vary` lines.
- Both are text only: the cart still receives ordinary tune text.

**Shared code.** Any helper used both by `generate` and by `varyBar` (masks, `semis`, the walk, the score) must
remain the byte-for-byte twin of the C++. Keep the generator-only extras outside those helpers, so a tool
change cannot move vary output.

**Voices.** Keep `fitVoices` on generated rows. Varied bars are still not fitted (map, fact 9), so R4's voice
guard is the only protection there.

---------------------------------------------------------------------------------------------------------------------

## 8. Testing and listening

### 8.1 Property checks (`console/tests/music_kit_test.cjs`, mirrored in headless `sec_music`)

**The corpus.** Every shipped cart's every section, every lane with a row, every loop bar, gens 1..64, under all
5 modes. Plus synthetic tunes in all 8 scale modes, including both pentatonic masks. The test reaches `varyBar`
through its optional `ctx` argument and always passes the context explicitly, so it can force a window position
and a level. (The default `ctx` is a fixed position, a single at pos 0, and is not the sequencer's value; see
R1.) The sequencer-level checks (1, 2 through `createVaryPlayer`, 12) use the real context.

| # | Check | Scope | Notes |
|---|---|---|---|
| 1 | Determinism: the same inputs give the same bar, called twice and in reverse order | all | also covers the mid-bar re-run |
| 2 | Twin equality: a per-mode corpus hash (FNV-1a over all outputs) computed in JS and in the C++ headless test equals one pinned constant per mode | all | new pins `VARY_CORPUS[mode]`; the tick-parity tests stay |
| 3 | Valid characters per lane; the bar differs from the written bar; the written bar returns after the window | all | the existing checks; the new designs must keep passing them. Today's "gen 2 differs from gen 1" is kept for scramble only: it is check 9's single case, and under motif or drums fill two gens may share a treatment or a ranking (same `gen >> 2`) by design |
| 4 | Every lead degree that the generator changed is in the mode mask (a kept skeleton note can sit outside a remapped pentatonic mask) | all | extends today's pentatonic check to every mode |
| 5 | Each strong-step lead onset **that the generator changed** is a chord tone, if a chord tone in the mask lies within 3 degrees of it; otherwise it is in the mask | scramble, motif, ornament, fill | written notes are not judged: composers put non-chord tones on beats (67 of 123 in the scramble sections) |
| 6 | Pinned skeleton steps keep their written pitch, per level: steps 0 and 8 and long off-beat notes always; at L1 the beat of steps 4 and 12 that `d1` did not open; at L2-L3 none of 4 and 12. An opened beat is its written pitch or a chord tone within 2 of it | scramble REPITCH, ornament, fill (steps 0-9); drift: strong steps within 2 degrees | exemptions: motif (5.3) and SHIFT (rotated by design); the counted unchanged-bar fix-up of 5.2 step 2 (it moves one pinned note; measured on 1,037 / 704 / 224 of 19,520 bar-gens at L1 / L2 / L3 of the shipped lead corpus, on 20 / 11 / 7 distinct bars; the test reports the count and gates it at 6% at L1-L3. L0 is reported only: 1,472 of 19,520 (7.5%), most likely because at L0 nothing is opened and KEEP favours the written pitch) |
| 7 | Depth, with J over onsets only: (a) J >= 100 * pinned onsets / n on every REPITCH bar (by construction; it guards the construction); (b) the corpus share of changed notes rises strictly from L1 to L3 (measured 38%, 54%, 64% on REPITCH bars), and so does the share of beat notes moved (13%, 30%, 39%); (c) corpus mean `leapx` (per bar, `max(0, leaps - written leaps)`) <= 0.25 at L1-L2 and <= 1.0 at L3 (measured 0.16, 0.18 and 0.74, the L3 figure with REPITCH forced on every window; 0.65 over all L3 windows); (d) corpus median `I3` is reported, not gated (measured 0 at L1-L3, see 5.2) | scramble REPITCH lead | motif and SHIFT are exempt; (b) is the check that the level is audible |
| 8 | Seam: on CADENCE and SINGLE bars only, with `t`, a **regenerated** last onset is within 2 degrees of `t`. STATEMENT and ANSWER bars have no seam (5.1) | scramble, motif, fill lead; ornament's step-15 ANTICIPATION | exempt: a pinned last note, and a bar whose seam mask was dropped by relax step 1 (the test counts those) |
| 9 | Few exact repeats, gen to gen+1, same loop bar, scramble lead. A bar is **forced** when it has 2 or fewer onsets outside the skeleton (185 of the 305 lead bars of the shipped corpus). Over the non-forced bars, the aggregate repeat rate is at most 5% at L1-L2 and at most 2% at L3. Forced bars are reported, not gated | scramble lead. Bass scramble, motif and ornament were **not measured** for repeats and are reported only, with no bound. Drum fills are covered by check 10b | measured on the non-forced bars (my reimplementation): 3.1%, 2.6% and 0.6% at L1, L2 and L3 (per-bar p95 9.5%, 11.1%, 4.8%). Forced bars: 37.1%, 33.5% and 10.8%. The old bound (at least 98% different, so at most 2% repeats over all bars) was not satisfiable: the forced bars alone put the L1 aggregate far above 2% |
| 10 | Monotone density, **per table**: for a fixed `gen >> 2` (so one PRI table and one ranking), the drum hits added at level L are a subset of those at L+1, on steps 0-11 of CADENCE and SINGLE fill bars (the ending owns 12-15) and on all steps otherwise. Across tables it is not monotone, by design | drums under fill, scramble and drift | needs the `ctx` override |
| 10b | Drums keep what is written: every written bit of a varied drums bar is still set (0 of 11,008 removed, measured); every full ending and pickup adds at least one hit on its steps (0 of 11,008 adding nothing after the family retry, measured) | drums fill | guards E1: fills, not holes |
| 10c | Motif keeps its beat notes: over the motif corpus, a transposed bar keeps at least 65% of its beat notes at ±1 and at least 80% at ±2 (measured 68-71% and 85-90%) | motif lead | guards the chord rule of 5.3 |
| 10d | Drift continuity: for every drift lane, bar(gen) and bar(gen+1) differ by at most one mutation, including at gens 32-33 and 62-63 (the ping-pong turns) | drift, all lanes | guards the wrap of 5.5 |
| 11 | Cost bound **per refresh**: a counted proxy (RNG draws, weight evaluations, inner-loop iterations) is at most 12,000 for all four lanes of one refresh. A stress cart calls `music_vary` every tick for 64 bars (a refresh on every step); the check records the maximum per refresh and the total per bar (at most 16 refreshes) | all, **both the JS and the C++ side** | C++: a counter compiled only into the headless test build; JS: a module counter that costs one add. The sequencer charges 0 units, so a counter is the only exact gate. Wall time stays in `music_bench.cjs` (wasm and wasm2js, run by hand) |
| 12 | Last Ember scenario: `music_model.cjs` replays a scripted run (title, then `play` for 4 minutes with the band driver's calls, then storm tiers 1-4 with the real section, transpose, tempo and override calls). The core and model match tick by tick, and there are at most 6 music records per tick | Last Ember | closes the coverage gap in 6.4; no absolute hash needed. The script includes 10 minutes at tier 4 with the band, section and valley calls of 6.3 |
| 13 | Ending reachability: for each shipped and proposed drums fill rule, over `bar_count` 0..127 and **every phase offset** of its section's loop, the count of full endings matches the phrase-gate table of 5.4 (`ph = bars == 8 ? 4 : bars`, `P = ph / gcd(cycle, ph)`), every full ending sits on a phrase bar `b % ph >= ph - gcd`, and its levels follow `min(3, 1 + cov + min(2, ruler(k)))`. For rules with `gcd == ph` (6/2 and 10/2 on 8 bars, 7/1 on 4), the offsets where nothing fires are listed in the test as the stated limit; the shipped re-entries of `main` (blaze_maze, mosskeep) are named | drums fill | guards the phrase gate, and keeps the E5 limit visible instead of hiding it |
| 14 | Reference vectors of 5.7 reproduce in both twins | per mode | regenerate them from the implementation at S1 if the pseudo-code was corrected |

**Not for CI.** Frechet Music Distance (Retkowski et al. 2024) needs a neural encoder and floats. It also
depends heavily on sample size and on the reference set.

### 8.2 Listening review

Tests show that the rules hold. They do not show that the music sounds better, and WuYun's authors reached the
same conclusion about objective metrics. **The listening review decides.**

**Material**, each clip rendered before (master) and after (branch):
- Last Ember `title`: 48 bars, before and after the cycle change (lead 8/3, arp 5/2, drums 6/2).
- Last Ember `play`: a 3-minute phase through the band driver (the speed ramp plus about 2 minutes at top speed).
- Last Ember `storm` through tiers 1-3, about 4 minutes. Mind the tier-3 key carry-over (6.1).
- Last Ember tier 4: 10 minutes through the band driver, once with `surge` and once without it.
- Drums isolated (other lanes muted with `music_lane`): each fill rule at L0, L1, L2 and L3 forced through
  `ctx`, so the ranked additions and the 12 ending shapes (4 families, 3 levels) can be judged on their own.
  Include Last Ember `play` bar 3, whose written turnaround leaves only 3 distinct tails (5.4), and a 128-bar run
  of one `every 4 for 1` cart, to judge whether 6-7 full endings plus pickups are enough drum variety.
- The 6 scramble sections.
- One motif, ornament, fill and drift section from two other carts, for example `cinder_run chase` and
  `mosskeep explore`.

**How to play it.**
- `plan_MUSIC_KIT.md` 1.4 records the user's requirement "Audio files, WAV export: none, never". So the default
  is a **local-only A/B page**, not shipped, under `console/tests/` or `tools/`. It loads both versions of
  `music_kit.js` and plays each clip through `audio.js` in the browser. The IDE Music panel with a dev-only switch
  would also work.
- Whether a local WAV render (for listening on a phone, never shipped) is acceptable is question 4 in section 10.
- Alongside the audio, a text dump of the rows: written, old gen 1-4 and new gen 1-4 per bar, like the map's
  `vary_bench.cjs`. That gives a visual check.

**Blind comparison.** Each clip pair is labelled X and Y, with the order shuffled by a fixed seed. The key is
revealed after rating.

**Rubric, per clip:**
1. Does it still sound like the written tune? (1-5) Did the notes on the beats move? (yes, or no; with the
   text dump the reviewer can check it)
2. Can you tell the varied bars from the written ones without the text dump? (most, some, none). "None" means
   the variation is too weak to matter; "most" with a low score on question 1 means it is too strong.
3. Does it sound like a loop? (1-5)
4. Wrong or ugly notes: count them, and give bar numbers.
5. Too busy, too sparse, or fine?
6. Preference: X, Y or the same.

**Decision.** The user decides. A suggested rule: a stage ships when "after" is preferred or equal on most clips,
with no new wrong-note bar, and no clip losing more than 1 point of recognisability. Record the ratings in the PR
and in `TODO.md`. Only then re-pin `VARY_CORPUS` and `PIN_GAME_MUSIC`.

---------------------------------------------------------------------------------------------------------------------

## 9. Implementation plan

Each stage can ship by itself. The code stages wait for Romi's Castle (PR #57 rebuilds the web modules). Every
stage changes `console/core/console_music.inc` and `web/console/music_kit.js` in the same commit, rebuilds the
web modules, and gets a listening review before any pin moves.

| Stage | Content | Pins that change, and why | Gate |
|---|---|---|---|
| S0 | Test bed, with no output change: the property checks of 8.1 that hold today (1, 3, 4), the corpus hash `VARY_CORPUS[mode]` in JS and headless C++, the op counters on both sides and the `music_vary`-every-tick stress cart (check 11), the Last Ember scenario (check 12), the A/B dump script and the local A/B page | None existing. New pins: `VARY_CORPUS[0..4]`, pinned to today's output | CI green |
| S1 | Plumbing: `VaryCtx` computed in `mu_refresh_vary` and `createVaryPlayer.refreshVary`, passed through but not used for output; optional `ctx` argument on `varyBar` (default: a fixed position); `vary_ruler`, `vary_cov`, `vary_bag_op`, `fy_shuffle`, `skel_mask`, `W` added; the reference vectors of 5.7 checked against the implementation (check 14) | **None.** `VARY_CORPUS` must stay equal, which proves the refactor neutral | CI green |
| S2 | Scramble: R1 + R2 for lead and bass (REPITCH with the level's opened beats, SHIFT at L3, the unchanged-bar fix-up), single draw (no best-of-3); drums scramble unchanged until S4. In the alternative order only (S6a already landed): **also the `tempest` lead scramble rule of 6.2 and the driver's tier-4 lead override on `tempest` bands**, so that cart never ships today's pitch shuffle | `VARY_CORPUS[scramble]`: new output by design. `PIN_GAME_MUSIC`: no pinned run reaches scramble or the storm | Checks 5-9 and 11 for scramble; listening on the 6 scramble sections and on `tempest` |
| S3 | Ornament and motif: R1 for both, R5 for ornament, the 8 motif operators with the deterministic chord rule on steps 0 and 8 (5.3; no repair walk) | `VARY_CORPUS[ornament, motif]`. `PIN_GAME_MUSIC`: unchanged if S6a has not landed (today's `std` run reaches only `play`'s drum fill). If S6a landed first it may change: under the new text the first varied `play` lead bar is bar 6 (tick 672) in band 0, but the driver moves the window as the speed rises. Confirm with `--print-pins` rather than predict | Check 10c; listening: Last Ember title, play and storm leads, plus two other carts |
| S4 | Drums and fill: R4 (3 PRI tables, the overlay ENDING table with the family retry, the phrase gate), plus R5's lead and bass fills | `VARY_CORPUS[fill]` and `VARY_CORPUS[scramble]` (its drums part). **`PIN_GAME_MUSIC std@1/2/4` changes**, because `play`'s drum fill bars are in the `std` run | Voice gate (`audio_test.cjs --voices`); checks 10, 10b and 13; listening, including drums isolated at each level (8.2) |
| S5 | Drift: R5 guards, the ping-pong wrap; drums drift on the ranked map; the optional 1/f offset behind its own A/B | `VARY_CORPUS[drift]`. `PIN_GAME_MUSIC`: unchanged if S6a has not landed (play's bass windows start at bar 8, beyond every `std` stretch). If S6a landed first it may change (the new arp rule varies bars 3-4, the bass bars 7-8); confirm with `--print-pins` | Checks 10d and 11 (gen 32 on wasm2js, by hand); listening on Last Ember bass and arp |
| S6a | Last Ember tune text (6.2: `title` cycles, `play`, `storm`, `tempest`, `surge` if composed) and the driver (6.3: bands, key rotation, valleys, escalation, lead and drums overrides). In the recommended order it ships all of it, because S2-S4 have landed. In the alternative order it ships **without** the `tempest` lead scramble rule, without the lead override on `tempest` bands (cleared there instead, see 6.3), without the tier-4 drums override, and with the `play` lead capped at 4/3 | **`PIN_GAME_MUSIC`** (the `play` text and lane volumes change). `< 20,000` framebuffer and globals parity: **must not change**. Rebuilds the web modules and re-stamps `console/web_module_inputs.txt` | The tests in 6.4; listening on the 3-minute `play` phase and 10 minutes at tier 4, with and without `surge` |
| S7 | Music tool: `GEN = 2` with dispatch, walk-weighted leads, phrase cadences, reroll search with the reference-free score (a prototype in 7), the stay-close reroll with `I3`, ranked drums, cycle suggestions | New gen 2 golden and preset pins; gen 1 pins unchanged | Blind listening (8.2) on best-of-16 against roll 0, per mood: the score ships only if its winners are preferred or equal on most moods; otherwise reroll stays a single draw |
| S8 | Docs: `docs/guide/40-console/10-dynamic-audio.md` (what each mode now does; the window plan; how `every/for` drive intensity); ROADMAP and TODO entries | none | review |

Recommended order, all after Romi's Castle merges: **S0, S1, S2, S3, S4, S6a, S5, S7, S8.**

- **Why S6a after S4.** With the proposed text, the `play` lead (ornament, up to 2/5), the storm lead (motif) and
  every drum fill run more often and at higher levels. Landing S6a first would make the player hear more of
  today's ornament, motif and stock endings (the holes of 5.4) until S3 and S4 land. After S4, every rule S6a
  turns up uses the new generators. S5 (drift) changes only the bass and arp, which S6a's rules already use at
  low coverage, so S6a need not wait for it.
- **The alternative, if the Last Ember gain is wanted early:** S0, S1, S6a, S2, S3, S4, S5, S7, S8, with S6a
  reduced. The `play` lead is capped at 4/3, the tier-4 drums override is left out until S4, and the `tempest`
  lead rule and the tier-4 lead override on `tempest` bands wait for S2. The arp layer, the coprime cycles, the
  key rotation and the valleys ship at once.

- **S6a waits for Romi's Castle too.** It needs no engine change, but a cart text change is still a module input:
  `tools/console_inputs_hash.sh` hashes the bundled `console/carts/*.ember`, and the modules embed the bundled
  carts. So editing Last Ember forces a module rebuild and a re-stamp of `console/web_module_inputs.txt`, the
  files PR #57 also rewrites. Shipping it before Romi's Castle would need the user's explicit agreement to
  rebuild the modules twice and resolve the stamp conflict.
- **Scramble never ships early.** In either order, the `tempest` lead rule and the tier-4 lead override on
  `tempest` bands (mode 0) land with S2 or later, so `tempest` never plays today's pitch shuffle.
- **Pins.** In the recommended order `PIN_GAME_MUSIC` is re-pinned at S4 (play's drum fills) and at S6a, and
  possibly at S5. In the alternative order it is re-pinned at S6a, S4, and possibly S3 and S5. Each re-pin follows
  a listening review with `--print-pins`.

---------------------------------------------------------------------------------------------------------------------

## 10. Risks and open questions for the user

**User decisions (2026-12-20).**
- Question 1: change modes 0-4 in place, with no legacy path.
- Question 3: write the `surge` section for tier 4.
- Question 4: local WAV renders are allowed for the listening review; they are never shipped.
- Question 7: keep the +1 key at tier 3, because it raises the intensity. Make it explicit in `sync_storm_audio`'s
  table (tier 3 maps to +1), so the code says what the game plays. Today tier 3 sounds +1 only because
  `music_scene` restarts the same tune by name (the engine keeps its transpose) and records 0 without sending it.
- Questions 2, 5, 6 and 8 proceed on this report's recommendations unless the user says otherwise.

**Questions:**
1. **Should existing carts keep their current output for old seeds?**
   - This design changes modes 0-4 in place. Every cart with a vary rule will sound different after its stage.
   - Nothing saves or hashes vary output except `PIN_GAME_MUSIC`, so no save data breaks.
   - Keeping the old output would need the new algorithms behind new mode numbers. Only 3 codes (5-7) are free,
     for 5 modes. Using them changes what `music_vary(..., 5..7)` means today (drift), and moves the headless
     test that pins the rejection of `mode 5`.
   - The ROADMAP's wording ("better output behind the same modes") favours in place. **Recommendation: in place,
     with no legacy path.** The A/B page keeps the old `music_kit.js` around for comparison only.
2. **May the generator read a rule's coverage (the varied share `for / (every + for)`, graded 0, 1, 2) as an
   intensity input** (5.1, `cov`)?
   - This gives carts an intensity knob through existing `music_vary` parameters, and it is the lever the 6.3
     driver uses to raise L with speed, tier and distance.
   - But it changes what `every` and `for` mean: they would no longer be only a schedule. Every shipped rule's
     level follows from it (table in 5.1).
   - The alternative is `level` from the `gen` ruler alone. The driver would then raise only the varied share,
     not the depth.
   - **Not recommended:** reading the seed's digits or `music_lane` volume as intensity. That would change the
     meaning of values that carts already pass.
3. **Is a second storm section (`surge`) for Last Ember's tier 4 wanted** (6.2, 6.3)? It is recommended, gated by
   a 10-minute tier-4 listening test with and without it. 6.2 has a hand-written draft (its own chords `0361`,
   tresillo rhythm, varied by motif) that parses; who writes the final version is the user's call.
   - **Without it**, tier 4 has one 4-bar lead. Over 10 minutes its written bars fill 171 of 450 bars, and the
     other 279 are variations of the same 4 bars, in 3 rotating keys. The generator cannot add material, and
     after about 4.3 minutes nothing new happens except the key and the valleys.
   - A second `play` section (an earlier draft's `ridge`) is not needed: `play` lasts about 3 minutes at full
     heat.
4. **Listening material.** `plan_MUSIC_KIT.md` records "WAV export: none, never". Is a local-only WAV render for
   the review allowed (never shipped, never in the product), or should the review use the browser A/B page only?
5. **Pacing valleys** (6.3): recommended at each tier-4 band start. Inside tiers 1-3, and the storm cue, they are
   optional. Wanted, or keep the run escalating only?
6. **Drum fill behaviour in other carts** (5.4).
   - With the phrase gate, the shipped `every 4 for 1` fills play a full ending in 1 window of 4, on a phrase
     end, at 4 to 5.5 hits on steps 12-15. The other windows get a pickup of 1-1.4 hits on steps 14-15. Today
     every window replaces steps 12-15 with a stock ending.
   - The `every 6 for 2` fills of blaze_maze and mosskeep `main` fire every window when `main` is entered on a
     phrase-aligned bar, and never when it is re-entered at the other 6 of 8 offsets. The cart fix is
     `every 4 for 2`.
   - Accept both, or change those carts' rules?
7. **Tier-3 key carry-over** (6.1). Is the +1 semitone at tier 3 intended? It is a one-line cart fix, but it changes
   storm audio.
8. **Tier-4 key rotation** (6.3). Rotating the tier-4 key by band (+2, +4, +5 semitones; today it stays at +2) is
   the cheapest audible change for long runs. It acts at once, possibly mid-bar. Wanted? And is +5 (a fourth up)
   too high for the `saw` lead's range at tier 4? Alternatively: rotate only between +2 and +4, or quantize the
   change by delaying it one bar.

**Risks:**
- **Twin drift.** Every new helper must be bit-equal in C++ and JS.
  - The rules: fixed RNG draw counts, `idiv`, `Math.imul`, no `sort`, explicit loops instead of intrinsics, and
    integers kept below 2^20.
  - The per-mode corpus hash (S0) catches a mismatch on every commit, and is a stronger check than tick parity
    alone.
- **Cost spike on wasm2js.** The estimates above are not measured. The whole bar's cost lands on one tick, and
  Last Ember already uses about 60% of its wasm2js row in `music_bench.cjs`.
  - Measure S2 (the lead walk) and S5 (drift at gen 32) on wasm2js on a phone-class machine, and the
    `music_vary`-every-tick stress cart (check 11), which forces a refresh on every step.
  - There is no best-of-3 left to cut. If the walk is too slow, cap the candidates per onset (for example the 7
    nearest degrees), which bounds the forward walk at 16 x 7 weights.
- **Voice budget.** Denser drums, a filled arp and ornament additions can push past 5 music voices. Varied bars
  are not voice-fitted. R4's `maxpop` guard is unverified; the voice gate is local and run by hand.
- **Taste.** The weights, bands and levels are guesses. The research gives their shape, not their values, and
  the listening review may reject a stage. Each stage is small, so it can be revised without undoing the others.
- **Short windows.** Most shipped rules use `for 1` or `for 2`. There, the R1 plan reduces to (statement, cadence)
  or a single. The phrase gain is largest for `for 3` and longer. In Last Ember the `play` lead reaches 3- to
  5-bar windows from band 2 on, and the tier 3-4 leads use 3- and 5-bar windows.
- **Thin evidence for runners.** No primary source on loop fatigue in endless runners was found. Section 6
  rests on general adaptive-music practice, and on one tempo study (Schabert et al., CHI PLAY '23 Extended
  Abstracts, n = 32).
- **Per-bar melodic overlap is low.** On Luo et al.'s best-rated measure (interval 3-gram Jaccard) a regenerated
  bar keeps almost nothing of its written bar (median 0 at L1-L3, 5.2). Recognisability rests on the kept rhythm,
  the pinned notes on steps 0 and 8, and contour. The listening rubric's first two questions decide whether
  that is enough. If not, open no beat at L1.
- **Tier 4 stays thin without new writing.** The generator varies; it does not compose. Without `surge` (or more
  sections), a 10-minute tier-4 run is one 4-bar lead in 3 keys (6.2).
- **Originality rule.** Every table here (`W`, `PRI`, `ENDING`, `PROX`, the type weights) is hand-written from music theory, as
  `plan_MUSIC_KIT.md` 1.3 requires. Mined corpus tables would need the user to change that rule.
- **Side finding, unrelated and pre-existing.** The parser rejects `sunward/audio.ember` line 158
  (`cue_victory_fanfare()`): a `-` in its drums row. So the victory fanfare never plays. It belongs in `TODO.md`.

---------------------------------------------------------------------------------------------------------------------

## 11. Sources

**What the read-status column means:**
- **full**: the whole document was read.
- **part**: named sections were read verbatim.
- **fetch-summary**: seen through a summarising web-fetch tool.
- **abstract**: only the abstract or landing page was read.
- **snippet**: only a search result was seen.
- **not read**: cited from another source.

**Who read what.** Statuses are those the research passes recorded. The three sources marked "abstract (read
for this report)" I fetched myself on 2026-12-20. In the revision I also read the Schabert et al. PDF text and
its DFKI publication page, and the Luo et al. HTML full text through a summarising fetch. No source here is "full" unless the status says so.

### Machine learning on symbolic music
| Source | Year | URL | Read |
|---|---|---|---|
| J. Thickstun, D. Hall, C. Donahue, P. Liang, "Anticipatory Music Transformer", TMLR | 2023/2024 | https://arxiv.org/abs/2306.08620 | abstract, plus full text (first 100k characters, fetch-summary) |
| L. Min, J. Jiang, G. Xia, J. Zhao, "Polyffusion", ISMIR | 2023 | https://arxiv.org/abs/2307.10304 | abstract |
| A. Lv, X. Tan, P. Lu, W. Ye, S. Zhang, J. Bian, R. Yan, "GETMusic" | 2023 | https://arxiv.org/abs/2305.10841 | abstract |
| P. Pasquier, J. Ens, N. Fradet, P. Triana, D. Rizzotti, J.-B. Rolland, M. Safi, "MIDI-GPT", AAAI | 2025 | https://arxiv.org/abs/2501.17011 | abstract, plus full text (fetch-summary) |
| C. Zhou-Zheng, P. Pasquier, "Adaptable Symbolic Music Infilling with MIDI-RWKV" | 2025 (v2 2026) | https://arxiv.org/abs/2506.13001 | abstract |
| M. E. Malandro, "Composer's Assistant 2", ISMIR | 2024 | https://arxiv.org/abs/2407.14700 | full text (fetch-summary) |
| Z. Wang, L. Min, G. Xia, "Whole-Song Hierarchical Generation of Symbolic Music Using Cascaded Diffusion Models", ICLR | 2024 | https://arxiv.org/abs/2405.09901 | abstract, plus full text (fetch-summary) |
| Y. Huang, A. Ghatare, Y. Liu, Z. Hu, Q. Zhang, C. S. Sastry, S. Gururani, S. Oore, Y. Yue, "Symbolic Music Generation with Non-Differentiable Rule Guided Diffusion", ICML | 2024 | https://arxiv.org/abs/2402.14285 | abstract, plus full text (first 100k characters, fetch-summary) |
| D. von Rütte, L. Biggio, Y. Kilcher, T. Hofmann, "FIGARO", ICLR | 2023 | https://arxiv.org/abs/2201.10936 | abstract, plus full text (fetch-summary) |
| K. Zhang, X. Wu, T. Zhang, Z. Huang, X. Tan, Q. Liang, S. Wu, L. Sun, "WuYun" | 2023 | https://arxiv.org/abs/2301.04488 | abstract, plus the skeleton section (fetch-summary) |
| Y. Lv, J. Luo, B. Ju, X. Yang, "Small Tunes Transformer", MMM (arXiv preprint October 2024) | 2025 | https://arxiv.org/abs/2410.08626 | abstract |
| B. Yu, P. Lu, R. Wang, W. Hu, X. Tan, W. Ye, S. Zhang, T. Qin, T.-Y. Liu, "Museformer", NeurIPS | 2022 | https://arxiv.org/abs/2210.10349 | abstract, plus full text (fetch-summary) |
| X. Wu, Z. Huang, K. Zhang, J. Yu, X. Tan, T. Zhang, Z. Wang, L. Sun, "MelodyGLM" | 2023 | https://arxiv.org/abs/2309.10738 | abstract, plus full text (first 100k characters, fetch-summary) |
| N. Fradet, N. Gutowski, F. Chhel, J.-P. Briot, "Byte Pair Encoding for Symbolic Music", EMNLP | 2023 | https://aclanthology.org/2023.emnlp-main.123 | abstract |
| C. Ding, A. Gorle, S. Bhattacharya, D. Hasteer, N. Sagan, T. Weissman, "LZMidi" | 2025 | https://arxiv.org/abs/2503.17654 | abstract, plus full text (fetch-summary) |
| R. Yuan et al., "ChatMusician" | 2024 | https://arxiv.org/abs/2402.16153 | abstract |
| Y. Wang et al., "NotaGen" | 2025 | https://arxiv.org/abs/2502.18008 | abstract |
| K. Bhandari, S. Colton, "Motifs, Phrases, and Beyond", EvoMUSART | 2024 | https://arxiv.org/abs/2403.07995 | abstract |
| R. Guo, I. Simpson, C. Kiefer, T. Magnusson, D. Herremans, "MusIAC", EvoMUSART | 2022 | https://arxiv.org/abs/2202.05528 | abstract |
| S. Luo, Z. Guo, J. Shi, J. Reiss, "How Close to the Theme? Similarity-Label Conditioning for Game Music Generation" (arXiv:2611.01047v2) | 2026 | https://arxiv.org/abs/2611.01047 | abstract (read for this report), plus the HTML full text https://arxiv.org/html/2611.01047 through a summarising fetch on 2026-12-20 (Tables 1, 4 and S6 as the fetch reported them) |
| J. Retkowski, J. Stępniak, M. Modrzejewski, "Frechet Music Distance" | 2024 | https://arxiv.org/abs/2412.07948 | full text (fetch-summary) |
| P. Long, Z. Novack, T. Berg-Kirkpatrick, J. McAuley, "PDMX", ICASSP | 2025 | https://arxiv.org/abs/2409.10831 | full text (fetch-summary) |
| C. Raffel, Lakh MIDI Dataset page | n.d. | https://colinraffel.com/projects/lmd/ | page (fetch-summary) |

### Algorithmic composition, cognition, rhythm and tension
| Source | Year | URL | Read |
|---|---|---|---|
| F. Pachet, P. Roy, G. Barbieri, "Finite-Length Markov Processes with Constraints", IJCAI | 2011 | https://www.ijcai.org/Proceedings/11/Papers/113.pdf | part |
| A. Papadopoulos, F. Pachet, P. Roy, J. Sakellariou, "Exact Sampling for Regular and Markov Constraints with Belief Propagation", CP | 2015 | https://www.francoispachet.fr/wp-content/uploads/2021/01/papadopoulos-15b.pdf | part |
| F. Pachet, "Exact Regular-Constrained Variable-Order Markov Generation via Sparse Context-State Belief Propagation" | 2026 | https://arxiv.org/abs/2605.07839 | abstract (read for this report) |
| F. Pachet, "Attractive and Repulsive Pattern Control in Sequence Generation" | 2026 | https://arxiv.org/abs/2606.24911 | abstract (read for this report) |
| A. Papadopoulos, P. Roy, F. Pachet, "Avoiding Plagiarism in Markov Sequence Generation", AAAI | 2014 | https://ojs.aaai.org/index.php/AAAI/article/view/9126 | snippet |
| M. Pearce, "Statistical learning and probabilistic prediction in music cognition", Ann. N.Y. Acad. Sci. | 2018 | https://www.ebi.ac.uk/europepmc/webservices/rest/PMC6849749/fullTextXML | fetch-summary (first half) |
| E. G. Schellenberg, M. Adachi, K. T. Purdy, M. C. McKinnon, "Expectancy in Melody: Tests of Children and Adults", JEP: General 131(4) | 2002 | https://sites.utm.utoronto.ca/sites/sites.utm.utoronto.ca.glenn_website/files/download/JEPGeneral.pdf | part |
| P. von Hippel, D. Huron, "Why do skips precede reversals?", Music Perception 18(1) | 2000 | https://scilit.com/publications/d61da2e28fb69e0f7a57e22fd7fd1969 | snippet |
| I. Karth, A. M. Smith, "WaveFunctionCollapse is constraint solving in the wild", FDG | 2017 | https://escholarship.org/content/qt1f29235t/qt1f29235t.pdf | part |
| G. Toussaint, "The Euclidean Algorithm Generates Traditional Musical Rhythms", BRIDGES | 2005 | https://cgm.cs.mcgill.ca/~godfried/publications/banff.pdf | full (games pass); part (algorithmic pass) |
| J. Morrill, "On The Euclidean Algorithm: Rhythm Without Recursion" | 2022 | https://ar5iv.labs.arxiv.org/html/2206.12421 | fetch-summary |
| E. Gillet (Mutable Instruments), Grids manual | n.d. | https://pichenettes.github.io/mutable-instruments-documentation/modules/grids/manual/ | fetch-summary |
| E. Gillet, `grids/pattern_generator.cc` (GPL v3; idea only, nothing copied) | n.d. | https://raw.githubusercontent.com/pichenettes/eurorack/master/grids/pattern_generator.cc | fetch-summary |
| L. M. Smith, H. Honing, "Evaluating and Extending Computational Models of Rhythmic Syncopation in Music", ICMC | 2006 | https://www.mcg.uva.nl/mcg-2023/papers/smith-honing-2006.pdf | part |
| M. A. G. Witek, E. F. Clarke, M. Wallentin, M. L. Kringelbach, P. Vuust, "Syncopation, Body-Movement and Pleasure in Groove Music", PLOS ONE | 2014 | https://journals.plos.org/plosone/article?id=10.1371/journal.pone.0094446 | fetch-summary (first ~100k characters) |
| G. Toussaint, "A Comparison of Rhythmic Similarity Measures", ISMIR | 2004 | https://archives.ismir.net/ismir2004/paper/000134.pdf | part |
| M. Hutchinson, *Music Theory for the 21st-Century Classroom*, 10.1 "Introduction to Non-Chord Tones" | n.d. | https://musictheory.pugetsound.edu/mt21c/NonChordTonesIntroduction.html | fetch-summary |
| D. Huron, "Tone and Voice", Music Perception 19(1) | 2001 | https://www.scilit.net/publications/94cabd5623d929e69eb16f5bd5ad72a0 | snippet |
| J. A. Biles, "Life with GenJam: Interacting with a Musical IGA", SMC | 1999 | https://genjam.org/wp-content/uploads/2019/07/bilessmc99.pdf | part |
| E. W. Marvin, P. A. Laprade, "Relating musical contours", J. Music Theory 31(2) | 1987 | https://bibbase.org/network/publication/marvin-laprade-relatingmusicalcontoursextensionsofatheoryforcontour-1987 | snippet |
| T. Collins, R. Laney, A. Willis, P. Garthwaite, "Developing and evaluating computational models of musical style", AI EDAM 30(1) | 2016 | https://www.cambridge.org/core/product/2D13038AEC3BB894F1345C63F74F6CF4/core-reader | fetch-summary (first half) |
| F. Lerdahl, C. L. Krumhansl, "Modeling Tonal Tension", Music Perception 24(4) | 2007 | no URL recorded | snippet |
| D. Herremans, E. Chew, "MorpheuS", IEEE Trans. Affective Computing | 2017/2019 | https://ar5iv.labs.arxiv.org/html/1812.04832 | fetch-summary |
| M. Navarro-Caceres, M. Caetano, G. Bernardes, M. Sanchez-Barba, J. Merchan Sanchez-Jara, "A Computational Model of Tonal Tension Profile of Chord Progressions in the Tonal Interval Space", Entropy 22(11) | 2020 | https://www.ebi.ac.uk/europepmc/webservices/rest/PMC7712964/fullTextXML | fetch-summary |
| M. M. Farbood, "A Parametric, Temporal Model of Musical Tension", Music Perception 29(4) | 2012 | https://bpb-us-e1.wpmucdn.com/wp.nyu.edu/dist/f/11865/files/2020/08/Farbood_2012_Musical_Tension.pdf | part (abstract) |
| P. Prusinkiewicz, "Score generation with L-systems", ICMC | 1986 | https://algorithmicbotany.org/papers/score.icmc86.html | abstract |
| D. Quick, P. Hudak, "Grammar-based automated music composition in Haskell", FARM | 2013 | https://researchr.org/publication/QuickH13 | snippet |
| S. Ong, "Quasiperiodic Music", J. Mathematics and the Arts | 2020 | https://arxiv.org/pdf/2009.04667 | part |
| R. F. Voss, J. Clarke, "'1/f noise' in music: Music from 1/f noise", J. Acoust. Soc. Am. 63(1), pp. 258-263 | 1978 | https://doi.org/10.1121/1.381721 | not read (cited as given in `docs/planning/plan_MUSIC_KIT.md`; the Voss-McCartney generator is described there via https://en.wikipedia.org/wiki/Pink_noise, also not read for this report) |

### Game and adaptive music, endless runners
| Source | Year | URL | Read |
|---|---|---|---|
| P. Wolinski, *Decomposition Theory* (PhD thesis, University of Huddersfield); also the source for Collins's ten axes, quoted from K. Collins, *Game Sound* (MIT Press 2008, not read directly) | 2019 | https://eprints.hud.ac.uk/35278/1/FINAL%20THESIS%20-%20Wolinski.pdf | full |
| D. Crowley, "Adaptive Music with Elias - Tutorial Series - Part 1", Game Developer | 2018 | https://gamedeveloper.com/audio/adaptive-music-with-elias-tutorial-series-part-1 | fetch-summary |
| A.-S. Mongeau, "Behind the Sound of 'No Man's Sky': A Q&A with Paul Weir", A Sound Effect | 2017 | https://www.asoundeffect.com/no-mans-sky-sound-procedural-audio/ | fetch-summary |
| M. Booth, "The AI Systems of Left 4 Dead", Valve (slides) | 2009 | https://cdn.fastly.steamstatic.com/apps/valve/2009/ai_systems_of_l4d_mike_booth.pdf | full |
| B. Eno, "Generative Music" (talk transcript), In Motion Magazine | 1996 | https://inmotionmagazine.com/eno1.html | fetch-summary |
| T. Riley, *In C*, score and performing directions | 1964 | https://ccrma.stanford.edu/~cc/vox/InC.pdf | full |
| W. Phillips, "Horizontal resequencing and dynamic transitions ... (GDC 2021)", Game Developer | 2021 | https://www.gamedeveloper.com/audio/horizontal-resequencing-and-dynamic-transitions-for-game-music-composers-from-spyder-to-sackboy-gdc-2021- | fetch-summary |
| R. Gould, "The Programmed Music of 'Mini Metro' - Interview with Rich Vreeland", Designing Sound | 2016 | https://designingsound.org/2016/02/18/the-programmed-music-of-mini-metro-interview-with-rich-vreeland-disasterpeace | fetch-summary |
| J. Couture, "Turning road noise into music in Mini Motorways", Game Developer | 2022 | https://www.gamedeveloper.com/design/turning-road-noise-into-music-mini-motorways | fetch-summary |
| D. Kosak, "The Beat Goes On: Dynamic Music in Spore", GameSpy (mirror) | 2008 | https://moredarkthanshark.org/eno_int_gspy-feb08.html | fetch-summary |
| M. Z. Land, P. N. McConnell, US Patent 5,315,057 (iMUSE), LucasArts | 1994 | https://uspto.report/patent/grant/5315057 | snippet |
| "Protracker Module", MultimediaWiki | n.d. | https://wiki.multimedia.cx/index.php/Protracker_Module | fetch-summary |
| pylsdj documentation, "Chain" | n.d. | https://pylsdj.readthedocs.io/en/stable/chain.html | fetch-summary |
| S. Parkin, "Oral history of Rez recounts a marriage of game and music", Game Developer | 2016 | https://gamedeveloper.com/audio/oral-history-of-i-rez-i-recounts-a-marriage-of-game-and-music | fetch-summary |
| G. Schabert, M. Schubhan, M. Schmitz, M. Altmeyer, "Faster, Harder? Investigating the Impact of Changing Background Music Speed on Gameplay Performance and Player Experience in an Endless Runner Game", CHI PLAY '23 Extended Abstracts, ACM (venue and year from the DFKI publication page https://www-live.dfki.de/web/forschung/projekte-publikationen/publikation/13472; the PDF itself still carries ACM template placeholders) | 2023 | https://www-live.dfki.de/fileadmin/user_upload/import/13472_Faster__harder__Investigating_the_Impact_of_Background_Music_Speed_on_Gameplay_Performance_and_Experience.pdf | full (PDF text extracted myself on 2026-12-20; publication page read) |
| A. Hufschmitt, S. Cardon, E. Jacopin, "Manipulating Player Performance via Music Tempo in Tetris", ACM | 2020 | https://doi.org/10.1145/3383668.3419934 | not read (reference [11] in Schabert et al., same title and DOI as reported by the reviewer) |
| "Dynamic music in a hurry: creating an adaptive music system for Oshka", Game Developer | 2018 | https://www.gamedeveloper.com/audio/dynamic-music-in-a-hurry-creating-an-adaptive-music-system-for-oshka | fetch-summary |
| BIT.TRIP RUNNER layering: GamesRadar review; Giant Bomb wiki | n.d. | https://www.gamesradar.com/au/bittrip-runner-review/ ; https://giantbomb.com/wiki/Games/Bit_Trip_RUNNER | snippet |
| "Music of Red Dead Redemption", Wikipedia | n.d. | https://en.wikipedia.org/wiki/Music_of_Red_Dead_Redemption | snippet |

### Project documents
- `docs/ROADMAP.md`, section "Procedural Music: Modern Generation Techniques for `vary`" (the brief).
- `docs/planning/plan_MUSIC_KIT.md` 1.3 (originality rules), 1.4 (decisions, including "WAV export: none,
  never") and the source table (the Voss and Clarke row, line 266).
- Code read for this report: `console/core/console_music.inc` (lines 9-640, 650-700, 790-840, 848, 1030-1180,
  1225-1365), `tools/console_inputs_hash.sh` (header and file list),
  `console/carts/last_ember/hud_game.ember`, `constants.ember`, `hazards.ember`,
  `console/tests/music_kit_test.cjs` (vary section, muted copies), `console/tests/console_headless_test.cpp`
  (line 5889 and the muted-copy check), `console/tests/last_ember_bots/harness.cjs`.

---------------------------------------------------------------------------------------------------------------------

## Review log

Changes made in response to the review of 2026-12-20. Numbers marked "measured" come from my own Python
reimplementation of the revised pseudo-code (run from stdin, with the real `VaryRng`), not from the project code.

| Id | What changed |
|---|---|
| D1 | Hard rules are now masks: skeleton notes are single-bit domains, and in repair mode every transformed note that passes the unary checks is a single-bit domain (kept exactly); only failing notes are opened. Range and leap limit are computed from the reference bar, which is the transformed bar in repair mode. Octave displacement is guarded (`d + 7 <= 14`, `d - 7` only when `d >= 7`). Soft preferences use `1 << e` weights (8:1 between a step and a 4-degree leap), and KEEP is per level in exponent steps ({1, 0, -1, -2}). Measured: regenerated notes keep their pitch 50/36/25/17% at L0-L3, and leaps stay at 0.90-0.97 per bar against 0.85 written. CONTOUR as a hard mask was measured (20% empty domains, 8-11 distinct outputs per bar) and dropped, so contour is a soft term in REPITCH. Repair measured on 288 bar-transforms: 32% of notes opened, 35 empty domains, all from leap conflicts, resolved by relax step 2 (33) or 3 (2); the step-4 fallback in repair mode keeps the transform. Drift no longer claims the walk as its repair step. Sections 1, 3.3, 3.5, 4 (R2), 5.2, 5.3 rewritten. |
| D2 | J is over onsets only. Best-of-3 was measured with two scores (an onset-J band with 3-gram overlap, contour and leaps; and a defect-only score). The gains were small (about 0.2 leaps and 0.2-0.4 contour breaks per bar), with a pull toward the written bar, so best-of-3 is dropped from the console (D2's drop branch) and kept for the Music tool's reroll. The score functions (J, I3, breaks, leapx, seam) are the tests. Check 7 is replaced: J at least the skeleton share, the median J falling with the level, the measured [40, 90] range as a regression guard only, a leap-excess bound, and I3 reported. Added the finding that per-bar I3 is near 0 at L1-L3. R3 row, 5.2, 8.1 and 10 updated. Luo et al.'s r = 0.62 was re-checked by summarising fetch. |
| D3 | The level is `min(3, ruler(gen) + cov)` with graded `cov` (0, 1, 2 by the varied share; `for 0` = 2). There is no cadence level decrement. The cadence adjustment is made once, in counts (ornament A minus 1, steps 12-15 kept clear), and never on 1-bar windows (the new SINGLE role). Endings are a 4 x 4 table, so every family has every level (16 shapes), and every level is reachable (aligned-window ruler, verified by enumeration). Ornament counts are restated against today's (about 3.6 on `play` bar 0). Summary corrected (0,1,0,2,0,1,0,3 plus coverage). Added the level table per shipped rule shape (5.1) and per Last Ember rule (6.2). |
| D4 | The `play` bands are now 6/1, 5/2, 4/3, 3/4, 2/5 (cycle 7), so `cov` steps 0, 1, 1, 2, 2 and L rises. Every Last Ember rule was rechecked against the formula, with L per band and tier tabulated in 6.2. `tempest`'s lead is 6/3 at tier 3 (L1-L3) and 4/5 at tier 4 (L2-L3), not 4/1. The 6.3 coverage claim was rewritten to match. |
| D5 | The driver now covers tiers 1-4 and beyond: a tier-2 lead coverage raise, clearing overrides at tier 3, and tier-4 bands every 32 bars that alternate `tempest` with a second written section `surge` (`music_section`), rotate the lead and drum seeds, and open with a 2- or 4-bar relax valley. `surge` is promoted to a recommendation with a 10-minute listening test (question 3). The lcm headline is replaced by phase lengths estimated from the cart constants (6.1) and a "what a player hears" table for a 3-minute `play` phase and 10 minutes at tier 4 (6.2). |
| D6 | Additions are weak-first through a hand-written 3 x 16 priority table indexed by full step. There is no kick or snare on 0, 4, 8 or 12, and no stacking on an occupied beat. Scripted on `play` drums bar 0: snare@15, kick@10, then hats on 6 and 2. A listening clip isolating drums per level was added to 8.2. |
| D7 | S6 is split. S6a (text without the tempest and surge scramble rules, and the driver without its tier-4 lead override, which is also mode 0 = scramble) waits for Romi's Castle, because the bundled carts are module inputs (`tools/console_inputs_hash.sh`, checked). The scramble rules and the tier-4 lead override move into S2, so the cart never ships today's pitch shuffle. Summary item 6, 6.3, 6.4 and 9 updated. |
| D8 | Skeleton notes keep their written pitch unconditionally. The chord rule applies only to regenerated notes. The 67 of 123 count was confirmed with my own scan. Check 5 is scoped to changed notes and check 6 has no exception. A "did beat notes move?" question was added to the rubric. |
| D9 | The full drum ending is gated on a late loop bar, `b >= bars - gcd(cycle, bars)`, with 2-step pickups elsewhere. A plain `b == bars - 1` gate was enumerated over every phase offset and found never to fire for 4/2 rules in 4- and 8-bar sections entered at odd phases; the gcd form fires once per `P = bars / gcd` windows at every phase, at the cost of sometimes landing on loop bar 2 instead of 3. Its level counts aligned windows, because a plain `gen` ruler aliased to a fixed level. The `play` and `storm` drums are now 7/1 (cycle 8), so the written turnaround alternates with a generated one. `tempest` drums are 4/1 (cycle 5). The 5.4 table now covers every shipped fill rule with its section's bar count (4/1 in 8-bar sections: 1 in 8). Question 7 and check 13 (all phases) were updated. |
| D10 | Cost is stated per refresh (four lanes), with the once-per-step refresh after `music_vary`, `music_transpose` or a section switch explained (section 2). One number (12,000) is used in section 4 and check 11. Check 11 counts on both C++ and JS and adds a `music_vary`-every-tick stress cart. |
| D11 | `varyBar`'s fifth argument defaults to a fixed position (a single at pos 0), not "the sequencer's value". Tests pass `ctx` explicitly. The R1 row notes that repeated loop bars inside one window can now differ. |
| D12 | `MUS_ARP_VOL = [0, 4, 8, 12, 15]` (volumes 0-4; base arp volume 4 checked in `mu_arp`). The band is applied inside `music_scene()` right after `tune_play()`. |
| D13 | Resolved in the pseudo-code: skeleton domains are the written pitch; SHIFT is stated as the one rhythm-changing operator (L3 only); drift does not use the walk; every ending writes steps 12-15 only; `vary_bag_op` uses strict alternation for K = 2, with the K >= 3 fix-up explained as exact; check 10 excludes steps 12-15 on ending bars; `fy_shuffle` and the relax order are specified. Added 5.7 with reference vectors for scramble (2), motif repair, lead fill (2), drum fill and the drum ranking. **Gap:** for ornament and drift, 5.7 gives the context only, not a drawn output, because I did not reimplement those modes. |
| D14 | Schabert et al. is cited as CHI PLAY '23 Extended Abstracts (2023), from the DFKI page, which I read. Its stress result is now quoted exactly from the PDF text, which I extracted. 6.3 no longer says "changing tempo raises stress" loosely; it quotes the finding. Small Tunes Transformer uses 2025 (MMM) in both places. Hufschmitt is marked not read (reference [11] in Schabert). The Luo et al. read status was updated. |
| D15 | Added a verdict on a 1/f degree source (3.3): a stateless Voss-McCartney form fits the constraints, but it adds nothing within a bar. It is adopted only as an optional, listening-gated slow offset of the walk's tessitura and drift's direction (R5, 5.5), and as an option for the Music tool (7). Voss and Clarke is cited as not read. |

**Second review (2026-12-20), E1-E12.** All numbers in these rows come from my second Python reimplementation
(real `VaryRng` and `vary_mix_seed`, run from stdin), on the bundled carts, read-only. They are not from the
project code. The reviewer's figures for the first revision (drum ending hits, the 83% step-12 snare, 171 of
389 non-chord motif beats, 17 bars with no free onset) were reproduced first.

| Id | What changed |
|---|---|
| E1 | The drum ending is now an **overlay**: `ENDING[4][3]` (48 bytes) holds hits that are ORed onto steps 12-15 and never clears a written bit, so the step-12 snare and every written turnaround stay. The L0 row is gone; ending levels are `min(3, 1 + cov + min(2, ruler(k)))`, so cov-0 rules start at L1. Pickups on other window ends are ORed onto steps 14-15 too. If an overlay adds nothing, the next family is tried (deterministic, up to 3 times). Measured on the 172 fill bars: 4.24 / 4.99 / 5.53 hits on steps 12-15 at L1-L3 against 2.66 written (rev 1: 2.0 at L0); 0 written hits removed and 0 endings adding nothing in 11,008 cases. The `play` bar 3 vector now keeps `6.62` and becomes `6462`; the 3-minute `play` phase lists its 11 fills and their 3 possible tails, with the limit stated. The 128-bar accounts for the shipped 4/1 carts were redone (6-7 full endings at 6.0-6.2 hits, 18-19 pickups at 1.2-1.4 hits). New check 10b. Sections 1 (item 4), 4 (R4), 5.4, 5.7, 6.2, 8.1, 8.2. |
| E2 | Scramble REPITCH now has a level lever. L1 opens one weaker beat (step 4 or 12, chosen per window by `d1`), L2-L3 open both, each to its written pitch or a chord tone within 2; the leap limit widens by 1 at L3, with KEEP {1, 0, -1, -2}. SHIFT (rotation by 8 with re-attack, then REPITCH at L1 strength) is kept at L3 in half the windows as the one bounded rhythm operator, and today's full cell permutation is dropped with a measured reason (83% of beat notes moved, 2.70 leaps per bar). A deterministic unchanged-bar fix-up replaces the old fallback. Measured on the 6 scramble sections: 38 / 54 / 64% of notes changed at L1 / L2 / L3 (REPITCH), 13 / 30 / 39% of beat notes moved, exact repeats 5.8 / 4.8 / 1.1%, bars with 11 or fewer distinct outputs 3 / 4 / 0 (rev 1: 8-9 at every level), leaps at the written rate at L1-L2. Check 7 now gates the rising change share and a per-bar `leapx` bound (0.25 at L1-L2, 1.0 at L3; measured 0.16, 0.18, 0.74); check 9 uses a forced-bar rule (2 or fewer free onsets) and measured bounds (5% at L1-L2, 2% at L3 over non-forced bars; measured 3.1 / 2.6 / 0.6%). A rubric question asks whether varied bars can be told from written ones. Sections 1 (item 2), 4 (R1, R2), 5.1, 5.2, 8.1, 8.2. |
| E3 | Repair mode is removed. Motif keeps every transformed note, and a deterministic chord rule applies only on steps 0 and 8, only where the source note was a chord tone, searching in the transform's direction first. Measured on the 16 motif sections (104 bars, 389 beat onsets): beat notes equal to the transform 68 / 71 / 90 / 85% at +1 / -1 / +2 / -2 (today's snap: 34-50%); non-chord beats 132-156 of 389 (written 171). Inversions now pivot on the bar's centre (the first-note pivot clamped 5 notes of `storm` bar 0 onto degree 0). The `storm` +2 vector keeps its peak (`d` becomes `e`). SHIFT no longer uses repair. New check 10c. Sections 1 (item 3), 4 (R1), 5.1, 5.2, 5.3, 5.7. |
| E4 | Tier 4 is now stated as it is. The seed-rotation claim was dropped (5.6: the seed does not change a lead bar's set of outputs). Added: a key rotation per 32-bar band (+2, +4, +5 through `music_transpose`, owned by `sync_storm_audio`, with the mid-bar caveat), `surge` with its own chords (`0361`) and rhythm, drafted in tune syntax, which parses with `EP.Music.parseText` and passes `validate`, varied by motif, one escalation after 6 bands (lead 3/6, drums 2/3), and a ping-pong drift wrap so bass and arp never snap back at gen 33. A 450-bar simulation gives what a player hears with and without `surge`: written lead bars 171 of 450, 233 (or 192 with `surge`) different lead bars, 69% (76%) of notes changed per varied bar, and nothing new after about 4.3 minutes except key and section. Question 3 says this plainly; question 8 asks about the key rotation. Sections 1 (item 6), 3.8, 5.5, 5.6, 6.2, 6.3, 10. |
| E5 | The loop gate became a **phrase gate**: `ph = bars == 8 ? 4 : bars`, `gp = gcd(cycle, ph)`; when `gp == ph` it fires only on `b % ph == ph - 1` and states the limit. Enumerated over every offset: the 6/2 fills of blaze_maze and mosskeep `main` fire on every window at 2 of 8 re-entry offsets and never at the other 6; this is stated in 5.4 and put to the user (question 6) with the cart fix `every 4 for 2`. Check 13 now enumerates all offsets and lists those rules. The R4 row matches 5.4. |
| E6 | The unchanged-bar case is a rule (5.2): first the earliest unpinned onset moves to its nearest allowed degree; if none can, the weakest pinned note other than the first onset moves to its nearest in-mask chord tone. Check 6 names exactly that exemption and counts it (1,037 / 704 / 224 of 19,520 bar-gens at L1 / L2 / L3, on 20 / 11 / 7 bars of the shipped lead corpus), with a 6% gate at L1-L3; L0 (7.5%) is reported only. Check 9 now says that bass scramble, motif and ornament repeats were not measured. |
| E7 | (1) Motif's seam is a deterministic move of the last onset on CADENCE and SINGLE bars (5.1, 5.3). (2) The seam applies on CADENCE and SINGLE bars only, in the walk and in check 8. (3) `hist` crosses bar lines and rests, with no wrap; the ember_pong `clutch` vector fails the per-bar reading. (4) There is no repair walk; motif draws only `h`, `a`, `r2` from `rng_t`, and the chord rule has no draw. A tie vector (blaze_maze `maze`) fails the down-first snap order. (5) Check 3's "gen 2 differs from gen 1" is for scramble only. (6) Ornament and drift have drawn vectors (play bar 0 gens 1-2 and a CADENCE bar; title bar 0 gens 1-6 and 32-34). Their draw order is now explicit. (7) The questions are numbered 1-8 in order. |
| E8 | The recommended order is S0, S1, S2, S3, S4, S6a, S5, S7, S8, so S6a turns up only new generators and ships all Last Ember text and the driver at once. The alternative (S6a early) caps the `play` lead at 4/3, leaves out the tier-4 drums override until S4, and clears the lead override on `tempest` bands so `surge`'s motif override does not carry over; S2 then adds the `tempest` scramble rule. The S2 and S6a rows, the 6.2 and 6.3 comments and summary item 6 were aligned. Section 9. |
| E9 | Three hand-written PRI tables (pickup, offbeat, drive; 144 bytes), chosen by `vary_bag_op(seed, 3, (gen >> 2) + 1, 3)`. Measured: the most common first added hit falls from 83% of fill bars to 28%; a bar meets 5.2 different first hits over 32 gens instead of 1.6; the top first-two pair falls from 43% to 15%. Check 10 is per table. The drums-only clip judges drum variety. |
| E10 | Last Ember `title` gets coprime cycles: lead 8/3 (cycle 11), arp 5/2 (7), drums 6/2 (8, full ending on bar 7 of every pass). The text parses. Added to 6.2's text, level table and listening table, and to the 8.2 material. |
| E11 | Section 7 now defines a reference-free score (leap rate against a per-mood target, an arch per 2-bar phrase, final tonic, half cadence at bar 2, repeated-pitch runs) and shows one before and after tune per mood from the real `generate` with best of 16 (scores 5 to 3, 3 to 2, 8 to 3, and 2 unchanged). It is labelled a prototype; the `title` case shows the score penalising a deliberate idiom. `I3` is kept for the stay-close variant. The S7 gate is a blind comparison of best-of-16 against roll 0. |
| E12 | No change. |

Also fixed during this round: `0361` is Em, Am, **Dm**, F; steamworks' fill rules are `workshop` 4/1 and
`sandbox` 4/2 (both 8 bars), not `main`; the claim that opening no beat at L1 gives "about 30%" is marked
unmeasured; the tier-3 row of 6.2 now names the L3 SHIFT windows. The 32-bar scramble table, the corpus
check-9 run and the tier-4 simulation (no `surge`) were re-run after SHIFT moved to L1 strength, and reproduce
the numbers above. The tier-4 run with `surge` (motif on `surge` bands) was not re-run.

## Open issues from the third review

The third review (Fable, 2026-12-20) approved the report with changes: no blocker, four majors and eight minors,
all listed below as the reviewer wrote them. They were not revised on paper. Each round of paper revision fixed the
previous findings and raised new ones of the same kind, all about how the music would sound, which only a listening
review can settle. They are inputs to stages S0-S2: build the A/B listening page first, then settle these by ear.
The reviewer's numbers come from its own Python reimplementation of section 5, not from project code.

### F1 (major, musical): 5.4 (ENDING table, pickups, phrase gate), R4 row, 6.2 drums rows, check 10b

The holes are gone, but the drum endings now collapse to one small figure. All 12 ENDING shapes end with a snare on step 15, and at L1 three of the four families have the same steps 14-15 (`.2`). My reimplementation reproduces both drum vectors, the family order 2,0,3,1,3,0,1,2 and the hit means (4.28/5.00/5.55 against the report's 4.24/4.99/5.53; 0 written hits removed). Run over 128 bars at offset 0 with each shipped rule, it gives: (a) The 12 shipped 4/1 sections: 228 of 300 fill windows are pickups. 187 of those (82%) add exactly one hit, a snare on 15. Of the 72 full endings, 15 add only that snare, 13 add only a kick on 13, and 11 add three or more hits. (b) All 30 shipped fill sections: of 657 ending or pickup windows, 372 (57%) add only the snare on 15, 440 (67%) add at most one hit, and 59 (9%) add three or more. Today every window rewrites steps 12-15. (c) Last Ember as proposed: `play` 7/1 and `title` 6/2 add one sixteenth on step 13 in 16 of 16 fills; `storm` 7/1 does so in 13 of 16; `tempest` 4/1 adds only the snare on 15 in 21 of 25 windows. So ending levels 1-3 cannot be heard on the user's cart, and E9's stock figure has moved from the ranked additions to the pickups. The 28% first-hit figure (I get 27.9% and 5.21 distinct) is for non-ending bars; on `for 1` rules every varied bar is an ending bar. Check 10b (adds at least one hit) passes on all of this.

**Suggested fix:** Give pickups their own small table of 2-step shapes that do not all end on snare 15, chosen by the bag. Let L2-L3 endings span steps 8-15 or replace weak sixteenths (keeping the step-12 backbeat and written kicks) instead of only ORing onto 12-15. Start cov-0 full endings at L2. Where the written tail is already full (Last Ember bar 3), vary by substitution or move the fill to steps 8-11. Add checks: distinct tails per rule over 128 bars, and the share of endings that add 3 or more hits.

### F2 (major, musical): Summary item 1, R1 row, 5.1 (treatment seed), 5.2

The phrase plan does almost nothing for scramble, the mode the user named. Scramble's window draws are `d0` (SHIFT, used only at L3) and `d1` (which weak beat opens, used only at L1). At L2 and in non-SHIFT L3 windows no window-level draw is used, and each bar is redrawn from its own `rng_b`. Cov-2 rules never reach L1, so for blaze_maze `solar`, ember_pinball `multiball` and the proposed tier-4 `tempest` rule every non-SHIFT window is a run of independent re-pitchings. Measured on the 6 scramble sections with my reimplementation (it reproduces all five scramble vectors and the 5.2 table: 38.1/54.2/64.0% changed, 12.8/30.1/38.5% beat notes, repeats 5.8/4.8/1.1%): per-onset pitch offsets of consecutive bars in one window agree 20.9% of the time at L2 and 19.5% at L3, against 21.4% and 20.7% for bars from different windows. At L1 it is 41.5% against 37.7%. So 'the same operation is applied to successive written bars, which sounds like a sequence rather than noise' holds for motif, not for scramble; there the role only adds the seam on the cadence bar. Scramble also has no bag, so SHIFT can repeat in consecutive L3 windows. This is round 2's E2(e), still open.

**Suggested fix:** Share something a listener can follow. Options that stay stateless: draw a per-window offset template from `rng_t` keyed by step; or run the walk once on the STATEMENT bar and carry its offsets by step into the ANSWER bars, with the masks repairing them (2 walks); or pick one named treatment per window through the bag. Otherwise say in the summary that for scramble the plan adds only a seam. Add a check that same-window bars agree more than cross-window bars.

### F3 (major, musical): 6.2 (level table, what a player hears), 6.3 tier-4 driver, R6 row

The tier-4 driver holds the lead at cov 2 for the whole endless phase, so it never drops below L2, and the one escalation adds more of the same. My simulation of the no-`surge` case reproduces the report (171 written and 279 varied bars, 69.6% of notes and 48.2% of beat notes changed) and adds this: varied bars come in runs of 5, then 6, against 4, then 3 written; 260 of the 279 varied bars change at least half their notes; median J is 25. On `tempest`, my port of today's scramble gives J median 25, 76.5% of notes changed and 2.89 leaps per bar. The new design at L3 gives J median 25, 78.6% changed and 1.66 leaps (L2: 37, 61.1%, 1.40). So at tier 4 the new scramble moves as many pitches as the shuffle the report calls the recognisability problem. What it keeps is the rhythm, steps 0 and 8, and fewer leaps. Example at bar_count 157, L3: `8.a.c..a8.5.4.2.` becomes `8.7.a..68.7.6.3.` (2 of 8 pitches kept, leaps 1 to 3). With F2, the bars of these runs share nothing. The longest phase of a long run is therefore about two-thirds generated at the two deepest levels, where the report's own I3 is 0, before any listening has validated them. That is growth by added randomness. The valley only lowers arp and drums for 2 bars in 32; the lead never returns to the plain theme.

**Suggested fix:** Keep cycle 9 but default tier 4 to cov 1 (5/4 or 6/3), so L1 returns. Make bands breathe instead of escalate: alternate a theme band (written lead clearly stated) with a development band, and let the valley return the lead to written too. Keep 3/6 and L3 as options for after the listening review. State the tier-4 J and the longest varied run in 6.2 and add them to the 8.2 rubric.

### F4 (major, musical): 5.3 (operators 6 and 7, augmentation), check 10c, 6.2 storm row

Three of motif's new operators are unmeasured, and one is demonstrably bad. My reimplementation reproduces the three motif vector rows and the 68/71/90/85 table, then runs every operator over the same 104 bars. (a) Op 7 (octave displacement by note length) gives a mixed-register bar in 87 of 104 bars, because notes above degree 7 cannot go up. It adds 1.35 leaps per bar and widens the bar's range by 3.1 degrees on average. `storm` bar 0 `4.7.9..7b.9.7.4.` becomes `b.e.9..eb.9.e.b.`, and bar 1 `5.8.a..88.5.3.1.` becomes `c.8.a..88.c.a.8.`. It is 1 window in 8. (b) Op 6 with rot 4 puts beat 2's cell on the downbeat with no chord rule (`9..7b.9.7.4.4.7.`). That is the cell rotation 5.2 rejects for scramble. (c) Augmentation has no vector, no measurement and no stated order against the chord rule and the seam. It halves the onset rate of one bar in every window of 3 or more bars: 1 bar in 5 of the tier-2 storm lead (2/3) and 1 in 9 on `surge`, at the tiers where the report raises intensity. (d) Check 10c and 6.2's 'sequences that keep 68-90% of their beat notes' describe op 0 only. Inversion, retrograde, retrograde inversion and octave change 80-86% of a bar's notes, and only 22% of bars come out as an exact transposition at +1 or -1 (70% at +2, 53% at -2). Today 2 of 4 operators are transpositions; now 2 of 8 are, so motif as a whole moves further from the written bar.

**Suggested fix:** Drop op 7, or displace a whole bar or half-bar only when every note fits and fall back to op 0 otherwise. Restrict rotation to 8 steps. Drop augmentation or gate it to low levels, and specify its order (transform, augment, chord rule, seam) with a vector. Measure every operator, add per-operator rows to check 10c, and weight the bag toward transposition and sequence at low L.

### F5 (minor, clarity): 8.1 checks 5, 6 and 8 against 5.1, 5.2, 5.3 and 5.5

Three checks cannot pass on the designs as written (the same class as E6). (a) Check 5 covers motif and fill. But 5.3 keeps transformed non-chord notes on steps 4 and 12, and 5.5 writes `t - 3*dir` on step 12 with no chord rule. In my run 4,273 of 10,209 changed strong-step onsets (42%) in the motif corpus, gens 1-32, fail it, including the report's own vector `7.8.a..89.7.5.2.` (step 4 is `a` over chord 0). For the lead fill, 165 of 277 changed step-12 notes fail. (b) Check 6 lists ornament, but 5.5 keeps the octave leap on step 8 or 12 at L3, next to 'written notes are never changed'. (c) 5.1 applies the seam when the last onset 'is not pinned'; the walk tests `pos[n-1] not in sk`, so an opened beat gets no seam. 54 of 305 lead bars end on step 4 or 12. At L2 on CADENCE bars, 604 of 3,456 such bar-gens end with a regenerated note more than 2 degrees from `t`, which check 8 forbids.

**Suggested fix:** Scope check 5 to scramble's regenerated notes and to motif steps 0 and 8 with chord-tone sources. Exempt or drop the L3 octave leap in ornament. Decide the seam for opened beats (apply `near(t, 2)` to them too) and align 5.1, the walk and check 8.

### F6 (minor, missing): 8.1 checks 6 and 7; brief item 6 (similarity band)

The brief's 'similarity band to the written bar' is thin. Check 7(a) is J >= the pinned share. For an 8-note bar at L2-L3 that is 25, and it holds by construction, so nothing fails if the output drifts further. Motif, SHIFT, fill and drift have no band. Check 6's fix-up gate of 6% sits just above the measured 5.3% (I also get 1,037 of 19,520), so it is fitted to the result, not chosen.

**Suggested fix:** Add a lower bound per mode that can fail, for example corpus median J and contour agreement per level, and per operator for motif. Set the fix-up gate from a target, or report it without a gate.

### F7 (minor, clarity): 5.5, 5.7, section 9 (S1), check 14, 6.2

Spec and plan gaps. (1) 5.7 says the C++ must reproduce the vectors at S1, but S1 is output-neutral; the walk, motif, drums, ornament and drift arrive at S2-S5. (2) Check 14 allows regenerating vectors from the implementation, which makes them circular. (3) The bass walk, bass fill and drums drift are a few bullets each, with no pseudo-code or vector, yet S2, S4 and S5 ship them. (4) Drift's direction draw is prose ('weights from the up, down and repeat counts', 'the weight toward mean doubles'); the mapping of `dir` is not given, so I could not reproduce the drift vectors. (5) My ornament reimplementation reproduces all three ornament vectors, but only with ESCAPE read as one step from `cur` away from `nxt`. That is the pitch NEIGHBOUR gives whenever ESCAPE is allowed, so the type is redundant. NEIGHBOUR also steps away from the next note, so it widens a written leap by one degree. (6) The with-`surge` row of 6.2 was not re-run after SHIFT changed (the log says so), so its 192, 76% and 57% are stale.

**Suggested fix:** Attach each vector to the stage that implements it. Say which side wins when a vector and the code disagree. Write pseudo-code and one vector each for the bass walk, bass fill, drums drift and drift's direction draw. Define ESCAPE or remove it. Re-run the with-`surge` simulation.

### F8 (minor, feasibility): 6.3 driver (`storm_band`, key rotation), 6.4

Band changes splice. `n_music_vary` and `n_music_transpose` act at once and set `vary_bar = ~0u`, while `music_section(..., 1)` waits for the bar edge (checked in `console_music.inc`). The band clock starts on an arbitrary tick. So every 43 s the sounding varied bar is regenerated mid-bar under a new seed, the key has already jumped, and on section changes the outgoing section plays for up to a bar under the incoming band's mode override. In my tier-4 run one window reads SHIFT for 5 bars and REPITCH for the 6th, because the seed changed inside it. The report itself says seed rotation adds no material, so it only costs. As written, `storm_band()` also runs twice on a tier-change tick. The report states the key and section mismatch; it does not state the vary splice.

**Suggested fix:** Drop the per-band seed rotation. Put the tier-4 rules in the section text (tempest scramble, surge motif) so they switch on the bar edge, and call `music_vary` only at an escalation. Delay the transpose and lane calls to the next bar edge by counting the cart's own ticks.

### F9 (minor, cost): Section 4 (R4 cost, worst case per refresh), check 11

The drums estimate of 400-600 operations is low. The 48 RNG draws are about 500 operations alone (a Weyl step plus the murmur finalizer each). `vary_bag_op` runs 2-3 times per bar, each with two FNV mixes and two shuffles. A = 4 means four scans of 48 cells. My count is about 2,000-2,500. The four-lane worst case is then near 11,000, not 9,000, against the 12,000 gate of check 11. The new generator's code size in the wasm module and in `music_kit.js` has no budget, though the brief names the phone download. Tables are fine: 221 bytes by my sum.

**Suggested fix:** Restate the drums cost and the worst case. Hash only legal (step, voice) cells or select the top A in one pass. Add a code-size budget and measure it at S0.

### F10 (minor, missing): 3.1, 3.5, 3.8, section 11

Two on-topic works are missing. (a) C. Gao, F. Reuben and T. Collins, 'Variation Transformer: New Datasets, Models, and Comparative Evaluation for Symbolic Music Variation Generation', ISMIR 2024, pp. 154-163, https://zenodo.org/records/14877299 and https://ismir2024program.ismir.net/poster_72.html. It is about generating variations of a theme, has a video-game dataset (VGMIDI-TVar, 7,830 pairs), non-deep-learning generators, and a listening measure called 'variation success'. I read only the record and programme pages through a summarising fetch, not the paper. (b) Y.-J. Shih, S.-L. Wu, F. Zalkow, M. Müller and Y.-H. Yang, 'Theme Transformer: Symbolic Music Generation with Theme-Conditioned Transformer', IEEE Transactions on Multimedia, 2021/2022, https://arxiv.org/abs/2111.04093 (abstract page through the fetch): theme recurrence as a conditioning target. Also, the games note has an Ape Out entry (intensity-driven procedural drums) that the report dropped, though R4 and R6 are that idea.

**Suggested fix:** Read (a) in full. Take its rule-based baselines into 3.5 and its 'variation success' question into the 8.2 rubric. Cite Ape Out in 3.8 or say why it is left out.

### F11 (minor, musical): 5.4 phrase gate, summary item 4, question 6

E5 is disclosed, not fixed, and one more case is not stated. (a) The 6/2 fills of blaze_maze `maze` and mosskeep `explore` still play only pickups at 6 of 8 re-entry offsets. The cart fix sits in question 6 and in no stage. (b) For the 14 shipped 4/2 fill sections, every full ending lands on phrase bar 3 at even entry offsets and on bar 2 at odd ones (my run: 140 of 140 and 154 of 154). On bar 2 it is followed by the written turnaround bar. Most of those sections (`solar`, `multiball`, `boss`, `peril`, `danger`) are entered by `music_section` at an arbitrary `bar_count`. Summary item 4 says 'bar 3 or 7'; the 5.4 table says 2, 3, 6 and 7.

**Suggested fix:** Put the cart text changes in a stage once the user answers question 6. For 2-bar windows, play the full ending on whichever bar of the window is the phrase's last bar (the STATEMENT bar at odd offsets). Make the summary say 'late in the phrase'.

### F12 (minor, source): Section 11

No invented or misattributed source in eight further spot-checks; no correction needed. All were read through a summarising fetch unless noted. (1) F. Pachet, 'Exact Regular-Constrained Variable-Order Markov Generation via Sparse Context-State Belief Propagation', 2026, https://arxiv.org/abs/2605.07839 (abstract page: title, single author, 8 May 2026). (2) F. Pachet, 'Attractive and Repulsive Pattern Control in Sequence Generation', 2026, https://arxiv.org/abs/2606.24911 (abstract page: 8-gram self-reuse, Bach and Telemann, Weimar Jazz Database). (3) Y. Huang et al., 'Symbolic Music Generation with Non-Differentiable Rule Guided Diffusion', ICML 2024, https://arxiv.org/abs/2402.14285 and its HTML: Table 5 gives 2.486 unguided, 0.131 at n = 16 and 0.318 at n = 4, as the report says. (4) P. Pasquier et al., 'MIDI-GPT', AAAI 2025, https://arxiv.org/abs/2501.17011 (authors, venue, bar infilling and controls; the 20M parameter count is not on the abstract page, so not verified). (5) Z. Wang, L. Min and G. Xia, whole-song cascaded diffusion, ICLR 2024, https://arxiv.org/abs/2405.09901. (6) Y. Lv et al., 'Small Tunes Transformer', MMM 2025, https://arxiv.org/abs/2410.08626. (7) K. Zhang et al., 'WuYun', 2023, https://arxiv.org/abs/2301.04488 and https://ar5iv.labs.arxiv.org/html/2301.04488: the rhythmic skeleton is 33.8% of notes, it scored best, and objective metrics did not track musicality. (8) A. Hufschmitt, S. Cardon and E. Jacopin, 'Manipulating Player Performance via Music Tempo in Tetris', CHI PLAY 2020 Extended Abstracts, pp. 146-152, https://api.crossref.org/works/10.1145/3383668.3419934 (Crossref record; it matches reference [11] in the Schabert PDF text).

**Suggested fix:** None needed. Optionally mark MIDI-GPT's parameter count as taken from the full text, not the abstract.

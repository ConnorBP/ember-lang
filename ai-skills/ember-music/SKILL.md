---
name: ember-music
description: Write good music for an Ember Pocket game. Use whenever a game needs music or sound - a tune for the title, for play, for danger, a win or lose jingle, sound effects for actions - or when music sounds thin, cheap, shrill or the same all the time. Gives the tune text format, how a good tune is built (key and mode for a mood, a bass that moves, a melody with a phrase and an answer, drums that leave room, sections), tunes to copy, and the way the game switches between them.
---

# Music for an Ember Pocket game

A game without music feels unfinished; a game with one thin loop feels cheap. Write the music EARLY (second step, after something moves), in its own file `game/music.ember`, and give every moment its own tune. Copy an example from `tunes/` (next to this file, also at `.claude/skills/ember-music/tunes/`) and change it; do not start from an empty page.

## The shape of the work

1. Decide the MOMENTS of the game and a mood for each: title, play (maybe one per level or place), danger, win, lose. Most games need 3 tunes and 3 short cues.
2. For each moment pick key, mode and speed from the table below, start from the nearest example in `tunes/`, and change the notes.
3. Put each tune in music.ember in the block form (below), so that the editor's Music tab can open it as a piano roll. A game whose tunes are in that form shows its music in the editor; a tune written some other way may not be found.
4. Play it from the game: `tune_title();` in the title, `music_queue(...)` or `tune_play();` when play starts, and a CUE for every event (below).
5. Look at it: `node ember-kit.mjs music game` lists every tune, checks each with the Music tab's own reader, says what is weak, and draws a piano roll you can read as a picture (you cannot hear it; the picture shows the notes, the bass, the drums and how loud each lane is). If `help` does not list `music`, run `node ember-kit.mjs update`.

## The block form (always write a tune like this)

```ember
// @tune rain begin  gen=1 mood=wistful seed=1 rolls=0.0.0.0.0
// D dorian, 100 bpm, 8 bars, lead pulse vol 6. Call tune_rain(); to play it.
fn tune_rain() {
    music(r"""tune rain tps 9 key D mode dorian lead pulse 6 bass triangle 9 glide 90
lead   7...5.7.9...7.5.|4...5.4.2...----|...one row of 16 steps for each bar, a | between bars...
bass   r...r.f.r...o.f.|...
arp    ----3...----3...|...
drums  1...4...2...4...|...
chords 00304354
vary lead every 8 for 4 mode ornament seed 1709
    """);
}
// @tune rain end
```

The `// @tune NAME begin` and `// @tune NAME end` lines and the `fn tune_NAME()` around the text stay exactly so. `mood` is one of calm, tense, upbeat, wistful (only a label). Up to 8 bars, 4096 bytes, at most 16 words on a line (leave out options you do not need). Every row of a lane has 16 characters per bar and `|` between bars; `chords` has one digit per bar.

## The lanes (one row each, 16 steps a bar, a step is `tps` ticks of 1/60 s)

- **lead** the tune: `0`-`9`,`a`-`e` are steps of the scale (0 the key note, 7 the octave above it, `a`-`e` higher), `.` keeps the note, `-` is a rest, `~` slides into the next note. A note that is not followed by dots lasts one step.
- **bass**: `r` root of the bar's chord, `t` its third, `f` its fifth, `o` the octave, `.` keeps, `-` rest.
- **arp**: a fast arpeggio of the chord: `2`, `3`, `4` are ticks per note (2 is fast and bright, 4 gentle), `.` keeps, `-` rest.
- **drums**: `1` kick, `2` snare, `4` hat; add them to play together (`5` kick+hat, `6` snare+hat, `7` all); `.` or `0` nothing.
- **pad** (optional): long chord notes, `c` follows the bar's chord. Good for calm and night tunes.
- **chords**: one digit `0`-`6` per bar: the degree the chord stands on (0 is home, 3 or 4 a lift, 5 the relative minor).

Header words: `tps` (ticks a step: bpm = 900 / tps), `key` (C..B), `mode`, `lead WAVE VOL`, `bass WAVE VOL`, `glide MS`. Waves: square (hard, classic), pulse (thinner, nasal), triangle (soft, round), saw (buzzy, rich). Extras that cost a line each and help a lot: `filter bass howl cut 300 res 6 env 5 dec 140 drive 6` (a bass that growls), `duck 8 140` (the music ducks under each kick), `vary LANE every 8 for 4 mode ornament seed N` (after some bars the lane changes a little so the loop does not repeat exactly), `section NAME ...` (another part with its own lanes) and `order main:8 NAME:8` (the parts in order).

## Mood to key, mode and speed

| Mood | mode | tps (bpm) | lead | drums |
|---|---|---|---|---|
| bright, adventure, title | major or mixolydian | 6-7 (130-150) | pulse or square 7-9 | kick, snare, hat, with gaps |
| cozy, home, calm | pentatonic or lydian | 9-11 (80-100) | triangle or pulse 6-7, glide 90-200 | none, or a soft kick only |
| sad, night, wistful | dorian or minor | 9-10 (90-100) | pulse or triangle 6 | none to sparse |
| tense, danger, chase | phrygian or minor | 5-7 (130-180) | saw 6-7 | steady kick, hats on off-steps |
| mystery, cave, ice | lydian or phrygian | 9-12 (75-100) | triangle, slow | none |
| boss, finale | phrygian or minor | 5-6 (150-180) | saw 7, filter bass | full, with fills |

## A theme that returns

A game whose every tune is new has no voice. Write ONE short melody (two bars, five to eight notes, with one leap and one long note) and let it come back in every place and ending, changed. Players do not notice that it is the same tune; they feel that the game knows itself, and the ending lands because they have heard its first bar at the start.

Because `lead` rows are scale steps, the SAME row of digits sounds different when you change what is around it. Copy the motif's rows and change:
- **mode and key**: major at the title, dorian at night, minor at the end, phrygian in danger: the same steps, a different colour.
- **speed** (`tps`): slow it (11 to 14) for night and farewell, double it (5 to 6, or write the row with a dot between notes) for a chase.
- **wave and lanes**: a soft triangle with no drums for a quiet place; pulse with arp and drums for the title; a buzzing saw over a driving bass for danger.
- **how much of it**: the whole motif, then only its first bar, then the first bar with the last note left out (the ending that does not finish is the one people remember).
- **climb**: in a chase or a finale, repeat the motif a third or a fifth higher (add 2 or 4 to each step: `0.2.4.7` becomes `2.4.7.9`).

`tunes/theme.ember` has one motif in four forms (title, night, farewell, chase), each in the block form, ready to copy. Give the motif a name in a comment at the top of `music.ember` so that later tunes are written from it, and play the title tune again, changed, at the end of the game.

## What makes a tune good (and what makes it cheap)

Loudness counts: `node ember-kit.mjs music game` prints the mean level of each tune (`loudness: -23 dB`) and says QUIET or LOUD against the tunes of our games (between -27 and -15 dB as the kit plays them). A quiet tune is usually a lead at volume 5 or less over a thin bass: lead at 7, bass at 8, and an arp or chords fill it out.

- **A melody is a phrase and an answer.** Bars 1-2 say something; bars 3-4 say the same opening and end somewhere else; bars 5-8 go higher or lower and come home to the key note on the last bar. Repeat the first idea; do not write eight different bars.
- **Few notes, long notes.** Most steps of a lead are holds (`.`) and rests. A lead that plays a note on every step sounds like a ringtone. Leave the last bar of a phrase quiet (`----`) so the tune breathes.
- **The bass moves.** Root on the beat, then the fifth or the octave off the beat, the third on the turn (`r...r.f.r...o.f.`). A bass that is `r` on every beat for eight bars is the mark of a cheap tune.
- **The chords change.** `chords 00304354` goes somewhere; `chords 00000000` goes nowhere. Use 3 or 4 different digits in 8 bars, and end on 4 or 0 so it wants to loop.
- **Drums leave room.** Kick on 1 and 9 of the bar (`1...4...2...4...`: kick, hat, snare, hat), hats not on every step, a small fill in the last bar (`...2.22`). Drums on every step are noise.
- **Not too shrill.** A saw lead at volume 9 over a square arp hurts. Keep the lead at 6-7, the arp 3-4 ticks per note or gentle, and the bass the loudest of the low lanes.
- **Not too short.** An 8-bar tune is the least; 16 bars with a second `section` is a tune people do not tire of. `vary` lines are free variation: add one for the lead and one for the drums.
- **Sections are the game's mood.** Put a calm part and an intense part in ONE tune as `section`s and switch with `music_section("name", 1)` when danger starts and ends: the music follows the play without a cut.
- **A gap of silence is music too.** A title tune may rest in bar 8; a win cue ends on one long note.

## Playing it from the game

```ember
tune_title();                              // start a tune (returns 1 when it was accepted; 0 = the text was wrong, see the log)
music_queue(r"""tune ...""");              // swap to another tune at the next bar line (no cut)
music_section("danger", 1);                // switch to a section of the tune, at the bar line
music_lane(3, 0);  music_lane(3, 15);      // the drums out, and in again (lane 0 lead, 1 bass, 2 arp, 3 drums, 4 pad)
music_volume(10);  music_stop();  music_pause(1);
music_cue(r"""tune win ...""", 1);        // a short tune on top that gives the music back (tunes/cues.ember: win, lose, level)
music_duck(300);                           // the music steps back for 300 ms (a voice line, a big sound)
```

Every moment has its tune or a cue: title, each level or place, danger (a section or another tune), win and lose (cues, then silence or the title), a level up (a cue). Stop the music on a pause screen with `music_pause(1)`.

## Sound effects: a sound for every action

`voice(wave, vol)` then `tone(f0, f1, ms)` plays a note that slides from f0 to f1 Hz in ms milliseconds (wave 0 square, 1 pulse, 2 triangle, 3 saw, 4 noise for hits and whooshes; add 8 to the wave for a soft tone that swells and fades). Rules that make effects sound like a game:

- Rising pitch = good (a pickup: 500 to 900), falling pitch = bad (a hit: 400 to 80), a short high tick = a step or a menu move (1500 to 1500, 30 ms).
- Vary the pitch with the game's state (a pickup higher when the combo is higher, the catch of a bigger flame lower): the same sound twice in a row sounds dead.
- 40-120 ms for small things, 200-400 ms for big ones. Keep effects at volume 8-10 and the music at 6-7: the effects sit on top.
- Write them in music.ember as small functions (`sfx_pickup()`, `sfx_hit()`, `sfx_jump()`) and call them where the action happens; one place for all the sounds makes them easy to tune.
- Leave room: do not play 5 effects in the same tick.

## Mistakes to avoid

- One tune for the whole game: at least a title tune and a play tune.
- The tune is never started (`tune_x();` is not called from boot or a scene change): the game is silent. `check` warns about a game with no `music(` at all.
- A tune text over 4096 bytes or with a line over 16 words: `music()` returns 0 and the log says why. Shorten, drop options.
- A lane row of the wrong length: every bar row is exactly 16 characters.
- A drums row with `-` (use `.`).

The complete grammar, filters and limits: the `ember-console` skill, section 6, and `node ember-kit.mjs docs "music"`.

## What the editor can open

The editor's Music tab reads, names and keeps every line the engine plays (`pad`, `reverb`, `send`, `glue`, `duck` too), so a tune written with them opens as a piano roll. One limit stays: listening inside the Music tab does not play `pad`, `reverb`, `send`, `glue` and `duck`; the game does. So to hear them, play the game. `node ember-kit.mjs music game` still names a tune the tool cannot read.

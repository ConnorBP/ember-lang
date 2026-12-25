# plan_MORE_SCOREBOARDS: the six games that had no live board (2026-12-25, branch `feat/more-scoreboards`)

**Status:** built where it makes sense; what was left out is left out for a reason written here.
Background: `docs/ROADMAP.md`, "Global Scoreboards for Every Game" and the section at its end, "More Scoreboards".
A board needs a number that means something to a player: skill, not time spent, and not farmable. Where it does not,
there is no board.

## 1. The three decisions about games that had no board

**Romi's Glasskey Hall: a board, one per song.** A song is a short, replayable test of timing, so the number is the
song's score (`g_k_score`, at most 999,999: 100 + 2 x combo for a bright hit and 50 + combo for a good one), final the
moment the song is cleared; a song that falls silent or shatters posts nothing. There are four boards (`main` is the
first song, then `song2`, `song3`, `song4`) because the songs have different charts and a total across them would make a
new player wait for the last song before they can compete. The score cannot be farmed: the chart is fixed, a replay can
only match its own best, and the server keeps the better score of a name. The overlay is the shared one without colour 15
(`TIDE` is Romi's wings and nothing but her art may use it): `console/carts/glasskey_hall/scoreboard.ember` is the
canonical overlay with each colour 15 turned into colour 14, and `scoreboards_test.cjs` checks that byte for byte.

**ROOM 404: no board.** The game is a 15 to 20 minute mystery about a sensory-heavy evening, and its own design refuses
grades: the epilogue card has "zero letter grades, zero shame", resting is a valid ending, and none of the four endings
presents conformity as winning. Every number a run can produce is either a measure of speed (which rewards rushing past the
rooms, the opposite of the story and of its Calm mode) or of how few times the player rested or masked (which grades the
player for the very things the game says are fine). What the game does count, endings found out of four, clues out of
three and the two stamps, is a collection that saturates for every player who finishes it, so a board of it would be a
list of players tied at the top. It cannot be saved inside a run, which would make a time honest, but the time would still
reward the wrong thing. The local epilogue stats stay as they are. If the owner wants a speed board for people who like
that, "fastest CLEAR SIGNAL" is the only candidate that means something; it is a decision for them, not a default.

**Cairnlight: no board.** A peaceful building game has no round, no goal that ends and nothing a number could fairly
measure: cairns lit by a day would reward a day of grinding and a lucky world, and a leaderboard of it would turn a
place to rest into a race. It is also being changed on another branch (`feat/cairnlight-view`), so nothing in it is touched
here.

## 2. Ember Pong: the speed bonus is capped (owner's decision, 2026-12-21)

The board is live. A won 1P match scores the tier (1000, 2000, 3000) + 150 for each point the AI did not score + 5 per
second under the tier's par, with the speed term capped at `EP_SPEED_CAP` (995, below the 1000 between two tiers). The
cap is in `lb_match_points`, so it holds for a real player who is faster than every simulated one. The pars are the plain
P75 of the practiced simulated wins, from 72 wins per tier (twice the earlier sample). See the numbers in the ROADMAP
section and `console/tests/scoreboards/pars.json`.

## 3. Tidewatch and Mosskeep: the boards stay dark

The pars need a bot that plays the campaign the way a practiced player does, as Ember Pong's does for one match. None
exists. Tidewatch needs navigation of four dark sectors by sonar, the drydock economy and the Warden fight; Mosskeep needs
six chambers of puzzles, combat and Vael (the only automated part is chamber 2, `mosskeep_test.cjs`, which skips the rest
through debug commands). A scripted route would have no spread of skill, so its time would not be a P75 of anything. A
guessed par rescales every score when it is corrected, so the boards stay switched off (`TW_PAR_MEASURED` and
`MK_PAR_MEASURED` are 0) until real play, from the handheld or a person, gives the numbers.

## 4. What the server checks

The server (`tools/market/leaderboards.cjs`, `functions/api/v1/leaderboards/[[route]].js`) refuses a score that is not an
integer in [-2,000,000,000, 2,000,000,000], keeps the better score of a name and fixes a board's direction with its
first score. It has no limit per board: a score that is possible for the number type but not for the game is accepted.
That would need a ceiling per board in the server, which changes live behaviour and is left to the owner.

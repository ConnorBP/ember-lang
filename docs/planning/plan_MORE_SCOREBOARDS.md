# plan_MORE_SCOREBOARDS: the six games that had no live board (2026-12-25, branch `feat/more-scoreboards`)

**Status:** built where it makes sense; what was left out is left out for a reason written here.
Background: `docs/ROADMAP.md`, "Global Scoreboards for Every Game" and the section at its end, "More Scoreboards".
A board needs a number that means something to a player: skill, not time spent, and not farmable. Where it does not,
there is no board.

## 1. The three decisions about games that had no board

**Romi's Glasskey Hall: a board, one per song.** The number is the song's score (at most 999,999, in practice under 50,000), final
the moment the song is cleared; a song that falls silent or shatters posts nothing. There are four boards (`main` is the first song, then
`song2`, `song3`, `song4`) because the charts differ and a total would make a new player wait for the last song; the chart is fixed, so a
replay can only match its own best. The overlay is the shared one with each colour 15 turned into 14, because colour 15 is Romi's
and `scoreboards_test.cjs` checks that byte for byte.

**ROOM 404: no board.** Its own design refuses grades ("zero letter grades, zero shame", resting is a valid ending, no ending
presents conformity as winning), so a time would reward rushing past the rooms and a count of rests or masks would grade the
player for what the game says is fine. What it does count (four endings, three clues, two stamps) saturates for everyone who
finishes. It cannot be saved inside a run, which would keep a time honest, but the time would still reward the wrong thing; if the
owner wants a "fastest CLEAR SIGNAL" board for those who like that, it is their call.

**Cairnlight: no board.** A peaceful building game has no round and no goal that ends, so cairns lit by a day would reward grinding
and a lucky world and turn a place to rest into a race. It is also being changed on another branch (`feat/cairnlight-view`), so nothing
in it is touched here.

## 2. Ember Pong: the speed bonus is capped (owner's decision, 2026-12-21)

The board is live. A won 1P match scores the tier (1000, 2000, 3000) + 150 for each point the AI did not score + 5 per
second under the tier's par, with the speed term capped at `EP_SPEED_CAP` (995, below the 1000 between two tiers). The
cap is in `lb_match_points`, so it holds for a real player who is faster than every simulated one. The pars are the plain
P75 of the practiced simulated wins, from 72 wins per tier (twice the earlier sample). See the numbers in the ROADMAP
section and `console/tests/scoreboards/pars.json`.

## 3. Tidewatch and Mosskeep: the boards stay dark (bots not attempted)

The pars need a bot that plays the whole campaign the way a practiced or first-time player does, as Ember Pong's bot does for one
match, and none exists; this job did not build them. Tidewatch (4,229 lines) needs sonar navigation of four dark sectors, the drydock
economy and the Warden fight; Mosskeep (6,036 lines) needs six chambers of puzzles, combat and Vael (only chamber 2 is automated, in
`mosskeep_test.cjs`, which skips the rest through debug commands). Each is a job larger than the Pong bot. The rule recorded for them
is the first-time model's P90 completion time rounded up to 60 s (`pars/human.cjs`, `completionPar`), not Pong's P75. A guessed par
rescales every score when it is corrected, so the boards stay switched off (`TW_PAR_MEASURED` and `MK_PAR_MEASURED` are 0) until a bot or
real play gives the numbers.

## 4. What the server checks

Before this work the server (`tools/market/leaderboards.cjs`, `functions/api/v1/leaderboards/[[route]].js`) refused only a score that
is not an integer in [-2,000,000,000, 2,000,000,000]; it kept the better score of a name and fixed a board's direction with the first
score; it had no limit for a single board. Now a table `BOARD_MAX_SCORE` (the same in both files, parity tested) refuses a score above
the best possible run of a board: Ember Pong `main` 5045 (3000 + 7 x 150 + the speed cap 995, derived from the cart in the test) and
Glasskey Hall 13,950 / 29,900 / 36,550 / 46,900 (the perfect-timing run of each song, pinned by `glasskey_hall_test.cjs`; checked by
hand: a run of N keys with t held tails is the sum of 100 + 2 x min(combo, 50) over the keys + 50 t). Boards not in the table are
unchanged. Changing a game's scoring means changing its row; the server code is not deployed by this branch.

**Since 2027-01-01:** the table holds every board of every game (38 boards of 26 games) and is made from the games' sources:
`tools/market/board_table.cjs` writes `tools/market/boards.json`, which both servers read. Where nobody can name a highest score (an
endless run) the row says so. A changed constant changes the row, and a board without a row fails `market_boards_test`.

## 5. Ember Brawl and Wildfire Karts (2027-01-01, `feat/two-boards`)

The last two games that were meant to have a board and had none. What they count, and the numbers: `design_EMBER_BRAWL.md`, section 15, and `design_WILDFIRE_KARTS.md`, section 16.

| Game | Boards | The number | Shown as |
|---|---|---|---|
| Ember Brawl | `main` (WARM), `wild` | 100,000 for a fight won + the points of the fights won | `KING 06355`, `3 WON 04120` |
| Wildfire Karts | `main` (WARM cup), `wild` (WILD cup), `track1` to `track4` (one race) | ticks of the clock, **the lowest is the best** | `1:14.28` |

- **The overlay** is v3 with the values drawn by the game. Nobody copies it by hand: `node console/shared/scoreboard_own.cjs` makes both copies from v3 by a list of replacements, and `scoreboards_test` compares byte for
  byte. A game says with `LB_LOW` which end of the board is the good one.
- **The server** has known boards where less is better from the start; they had no lower end. Now a row with `best: "low"` needs a `min`, the time nobody can beat: the way, divided by the highest speed any kart can have,
  lengthened by the inside of the sharpest bend at the wall. The fastest bot is a third slower than that, and a time below it is refused.
- **The pages of the site write the values as the game does.** A row may name its display (`show`): a time with so many ticks a second, or steps with points above them. The servers hand it on with every answer
  (`boardFacts` in `rules.cjs`), `scoreWords` in `cart_market.js` writes it, and no game's name stands in the page. The practice scoreboard of the IDE asks no server: it has the same from `carts/index.json`.
- **The boards of a game are a list on the site**, with the names a player knows from the game (`label` in the row; a game with several boards needs one for each, in its own words and order). Both servers send the list with every
  answer (`boardList`). One board: nothing to choose. A community cart, whose boards nobody can name: the field to type in, as before. (One that names them: section 6.)
- **Six boards are not a menu:** LEFT and RIGHT turn the page of the same list, as in every other game with more than one board; the title opens the page one would look for (the cup of the chosen heat, or the tracks on ONE RACE).

## 6. Every game names its boards (2027-01-02, `feat/boards-for-all`)

A game from the community had boards of bare numbers, the highest first. Who wanted a board of times sent 100,000 minus the time, and the site showed points. Now lines at the top of its text say what a game of the
site says in `boards.json`:

`// @board NAME KIND "LABEL" [from N] [to N]`, for example `// @board main time "BEST TIME" from 900` and `// @board wild points "WILD CUP"`.

**One reader.** `web/console/board_words.js` reads the lines, for both servers (through `rules.cjs`) and for the page. They are comments to the language, so an older program plays such a game as before. They are
read when the game is published and kept with its entry (`boards`); from there `boardRule` gives a row like one of the table, and everything that asks for a row (limits, order, display, the list of names) needs nothing new.

**What was decided, and why**

| Question | Answer |
|---|---|
| Which kinds | `points` (the highest first), `fewest` (the lowest first, a number: strokes, moves), `time` (the lowest first, ticks of 1/60 s, shown as a time). Without `fewest` a golf game would have to call its strokes a time. |
| How many boards | 12. Our own games have 6 at the most, and the lines must fit into the first 32 lines of the text, where the `@cart` lines are read. |
| Names | The name a player reads: 1 to 16 printable plain letters (ours have 14 at the most), no two alike in one game. It is as public as the title, so the reviewers of a new game are shown it. |
| Limits | A time is 1 or more in any case. `from` and `to` say what else the game knows to be impossible. They count for what is on the board, too: an update can take impossible times off what is shown. Nothing is thrown away by them, for limits can be a mistake: what does not count is kept, and is back when they are put right. |
| A line that is not right | The game is not published, and the answer names the line and what is missing. Nothing is guessed, and nothing is passed over in silence: a comment line that was meant as one (`@Board`, three strokes, a sign that ends a line for some programs, too far down, too long) is a mistake, too. Meant is a line with two words at least whose second is a kind, or with quotes, or with `from` or `to` and a number. Any other comment that begins with the word is a hint on the publish page and stops nobody. |
| Boards without a line, in a game that has lines | Closed. The lines are the whole list, as the table is for our games. |
| A game without lines | As it was, in everything. |
| A board that changes its kind in an update | It begins with an empty list, and the old one stays beside it (`shelfOf`: `main`, `main.l`, `main.t`) and comes back with the kind. Refusing the update would have been simpler, but then nobody could repair a board that was points by mistake, and that is every board of times there is today. |
| Players who still have the older version | They send the old kind to the same name. The entry notes since which version a board counts what it counts (`boards_turned`), and a score of an earlier version, or one that does not say its version, is refused there. The note outlives an update without lines and a game that is taken off and brought back. Such a game begins at version 10000 again, so numbers alone are not enough: the highest number the name ever had is carried along (`version_top`), and the version that is in the Market now counts whatever its number is, unless the sender gives the hash of another text (page and handheld both send it). |
| Names for points that had none | The list stays: a board without a line counted points. |
| The games of the site | Nothing in a text or an entry touches their boards: every question asks for the name of the game first. |

- **The list of all games does not carry the boards.** Every player's program reads it and takes half a megabyte at the most; 300 games with 12 boards would fill most of that. The answer of a scoreboard names them.
- **The practice board** reads the text that runs, before it was ever published, and refuses what the Market would refuse, with the reason in the Log.
- **An administrator who takes a player off a board** takes them off all its lists.

Tests: `market_board_words_test` tells the life of one game to both servers (published, turned into points, back into times, without lines, taken off, brought back, a player taken off), with 14 rules taken out one at a time; 10 more for the
reader. `market_boards_test` sends 700 random scores to both servers. `leaderboard_test` plays such a game on the real module; `ui_check`, section `scores`, looks at the page.

**Looked at by somebody who wanted to break it** (2027-01-02). Repaired, each with a test: a game taken off and published again was shut for its own players, or took the old kind; narrow limits lost scores on the local server and hid
them for a day on the site; looking at boards nobody has played used up the day's lists of the store; 1,000 impossible scores hid the real ones (now 5,000 would). A second look found that the reader's own repair had made it slow: an expression that goes back over a line of carriage returns
let a link of 637 letters stop the page for a minute. The reader is one walk over the text now, and a test reads thirteen texts of 1 MB that were made to be slow. Known and left:
- After a game came back with a lower number, a player one update behind is refused although the kind is right, until the numbers pass the highest one of before.
- Local server only: a name stands twice on a board when narrow limits are followed by an update without lines, until the next score.
- For up to 60 seconds after an update another place in the world still has the old entry. A score of the new version that arrives there goes into the old list: the player's time is missing until they are faster or play again.
- An administrator who takes a player off one board costs three of the day's 1,000 lists, before one.

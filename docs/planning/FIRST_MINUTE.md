# The first minute of every game

Every game of the console and of the Market as somebody sees it who has never played it (1 January 2027; not Cairnlight, which has tests of its own). Each was played three ways without
a screen: nobody touches a button; a newcomer who waits a little, walks about and presses A at what looks interesting; a reader who does what the words say. The strips of pictures
were looked at one by one. (The small examples and the shader pictures were played the first two ways only.) What a machine can judge of it is a test for all games now: `console/tests/first_minute_test.cjs`.

Ranked by harm: **lie** (a sign or a picture that is not true), **dead end** (a newcomer cannot go on), **silence** (nobody says what it is about), **looks**.

## What was found

| Game | What the first minute was like | Harm | Now |
|---|---|---|---|
| Cinder Run | The sign `<<< TURN LEFT` stood there before a press counted: who obeyed it at once only changed the lane and ran past the turn. Ten readers of its words came 27 to 29 m far; told the obstacles as well, none passed this turn at 112 m. The first hole came after 2 seconds without a word, `TEMPLE CRASH!` did not say what would have helped | lie, silence | `LEFT TURN AHEAD` first, the button when it counts; until 150 m are run each obstacle is named and then its button; the end says what to do better. Ten readers of ten run 600 m and more |
| Ridge Run | Gas alone always stops at 54 m, on the first steep hill. The nitro that climbs it stands in one line of the title | dead end | `STEEP! HOLD UP: NITRO` before the hill until 100 m are driven; who hangs on it, and who ran dry there, reads what was missing. Readers come 180 m far |
| Sunward | A tactics game without one word of its goal: `SKY-CAMP`, `A:ACT START:MENU SEL:ORD`; `A:MOVE HERE` also where one cannot go, and then nothing happened | lie, silence | The goal stands over the board until a button is pressed; the bottom line names the next step until a battle is won; `NOT THERE: CHOOSE A BLUE SQUARE`; a defeat says why |
| Tidewatch | One dives and nobody says for what; at no air one stands in the harbour | silence | `FIND THE GOLD RELICS`, what sonar and hook do, low air, the way home with the first relic; the end says no air or no hull |
| Lantern Wall | `NOTHING CAN GO HERE`, on and on, and nobody said where something can | dead end | `FLY TO A RING. A: BUILD A TOWER`, `RINGS: TOWERS. GREY PATH: TRAPS`, then `START: BEGIN NIGHT` |
| Ember Pinball | `HOLD` beside the ball: hold what? Taps of A only twitch it, for ever | dead end | `HOLD A`, and `LET GO` when the spring is full |
| Warmlings | In the first lesson A does nothing beside the marked pair. A lost house was five presses away | dead end | The way back to the pair is said; `START: TRY THIS HOUSE AGAIN`, two presses |
| Steamworks | `NOTHING TO CUT THERE`, without where; a title line lost in the pipes | dead end, looks | An arrow at the plug of the first lesson; the line has a dark ground |
| Spire Flight | The card with the goal and the buttons went by in 1.5 seconds; who tapped A or none flew through the enemies | silence | The first card waits 6 seconds or for A; `HOLD A: FIRE` comes back until A was held once |
| Mosskeep | The prologue left after 4 seconds; the first chamber did not say what it wants | silence | It waits for A (12 seconds at most); first the stone, then the key and the red door; a fall says what hurt |
| Iron Crater | A tap of A shoots into one's own hill; `HOLD A` stood only in the title | silence | The first stage says aim and power, let go, and `TOO SHORT? HOLD A LONGER` until a shot has hit |
| Kiln Stack | `A:ROT B:HLD U:DRP S:CCW`, `HEAT`, `READY`, `HOT!` | silence | `FILL A ROW!` until a row is fired, `TOO HIGH`, buttons in words |
| Last Ember | Out after nine seconds, and by what? Nobody said that the sparks are food | silence | The end names it (`BY AN ICE SHARD: JUMP IT`); the title says what to eat and what to jump |
| Lantern Cross | Repaired in December. The last life went without a cause | silence | One line under `DUSK FALLS` |
| Romi's Castle | The first garden named no button and no way | silence | The top line says `A JUMP B CAST`, `< TO THE HALL`, `START: GOAL` in turn until the first gift |
| Room 404 | `A KNOCK AT NIGHT. ASK ON FLOOR 4`, but how does one leave? `SEL:C` in the title | silence | `LEAVE BY THE DOOR. ASK FLOOR 4`; the title in words |
| Homefire | `A IN THE GRAIN ZONE`: which zone? | silence | `A WHEN THE LINE IS IN THE ORANGE` |
| Glasskey Hall | The result's longest line touched both sides of its frame | looks | Shorter, inside |
| Blaze Maze | Good. The goal was nowhere in words | silence | `EAT EVERY DOT!` in the first maze |
| Hello | The spark could leave the picture and never came back | dead end | It stops at the edge |
| Ember Spark (Market) | Three things fall, and nobody said which are good | silence | `CATCH`, `CATCH`, `DODGE`; the end says what feeds the fire |
| Glasskey Hall, Lantern Wall, Romi's Castle, Room 404, Spire Flight, Steamworks, Sunward | The title named no button at all | silence | `UP DOWN: CHOOSE   A: GO` |
| Drift Rock, Prism Break, Ember Pong, Updraft, Wyrm Grid | Goal, buttons, danger and way back are clear, and there is a reason for a second run | | unchanged |
| Ember Brawl, Wildfire Karts | `FIRST TIME HERE?` and a lesson; the end of a fight explains the blow that hit. The kart drives by itself and says so | | unchanged |
| Star Hopper, Glacier Slide (Market) | Clear enough. Glacier Slide does not say that one slides until something stops one: the first push shows it. Star Hopper's `PAUSED` does not say that START goes on | | unchanged |
| Endless, Voxel, Farm, the shader pictures | Examples of the guide. Farm leads by the hand. Endless and the shader pictures name no button | | unchanged |

No rule, no difficulty, no score and no save changed: every new line stands only until a newcomer has managed the thing once, and that is read from what the save already holds.

## What the test holds every game to

1. Nobody touches a button: within ten seconds a line names the button that begins, and that button begins. (Seven titles failed.)
2. In half a minute of a newcomer's play no word leaves the screen, lies on another or stays half covered.
3. A lost run says why, names a button, and two presses at most lead back. A new game needs a line in `console/tests/first_minute/endings.cjs`. Where a picture says it, the line names
   what is seen: that part is judged by eye.
4. The repairs above, each with the repair taken out as its control.

`console/tests/first_minute/words.cjs` is what makes this possible: it runs a game with its `text`, `num` and `cursor` calls wrapped, so a test reads the screen as a person does
(`g.reads(/HOLD A/)`), letter by letter as far as it can still be seen.

## Lessons

- The worst faults were not found by looking. A player who obeys the signs, a fifth of a second late, found the lie in Cinder Run and the wall in Ridge Run. Every sign that asks for a
  button wants such a reader.
- A sign has to stand long enough to be read: the first try in Ridge Run was right and was gone after 20 ticks.
- A refusal must say where, not only no.

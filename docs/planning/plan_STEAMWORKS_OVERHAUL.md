# plan_STEAMWORKS_OVERHAUL: steam pressure, 22 new chambers, and decisions instead of valves

Status: design, 2026-12-23. The rules and all 22 chambers run on a prototype (a small program that is the reference for
the cart); no cart code is part of this document. Cart: `steamworks`. Queue: TODO.md "Steamworks Overhaul", docs/ROADMAP.md
"Steamworks Overhaul: Challenge and Performance". It replaces the open follow-ups (2), (5), (12), (13) and (14).

**The requests.** User, 2026-12-19: "It's just not fun. It is not challenging. Half of the puzzles are just clicking on two
valves in any order to fill a hole. That sucks." Also: it "still has performance issues sometimes". User, 2026-12-23: "for
steamworks we should try to emulate steam pressure pushing other fluids if possible".

**The answer in one paragraph.** Steam becomes a real pressure. Every closed space has a gauge; pressure is counted in cells
of water, so "8" lifts water 8 cells. From this one rule come lifting, blowing through, suction, air locks, water seals and
bursting plugs, and nearly every chamber is a small machine in cross-section whose behaviour the player can work out before
touching it. 22 chambers in five acts replace the 30. Each was played on the prototype with its solution, with its obvious
tries, with human delays, with random mashing, and with every order of its moves (in chambers 7 and 22 with as many as fit into a
minute of computing).

## 1. What the 30 chambers ask for today

Sorted from the level code, the hints, the follow-up notes in TODO.md and one picture of each. "Told" means that the hint line
states the order, so that nothing is left to decide.

| Kind of decision | Chambers | Count |
|---|---|---|
| None: open or dig everything, any order | 1 First Flow, 2 Pressure Rising, 4 Twin Valves, 6 Alchemist Flue, 9 Triple Forge, 10 Grand Alchemy, 12 Cinder Fuse, 17 Cistern Steps, 18 Oil Pump, 22 Twin Turbines, 24 Curtain Wall, 26 Double Boiler, 27 Still Waters, 29 Last Light | 14 |
| An order, but told | 3 Obsidian Bridge, 7 Obsidian Dam, 8 Oil and Fire, 11 Sluice Meter, 21 Cooling Moat, 28 Pressure Chain | 6 |
| Where to put clay | 5 Lava Siphon, 15 Clay Ration, 16 Spark Gap, 23 Reclaimed Clay, 30 Master Forge | 5 |
| Timing or counting | 14 Split Crucible, 20 Molten Tide, 25 Lava Airlock | 3 |
| A route, or a sequence with one wrong turn | 13 Undercroft, 19 Steam Ladder | 2 |

**What stays, what goes.** No chamber survives as it is: steam is no longer a cell, a turbine is no longer a box that eats
steam, and the maps were built around both. Ideas that live on, rebuilt: 3 and 7 (lava on water makes stone) in 13; 8 (oil as
fuel) in 11; 11 (read the height of the outlets) in 16; 12 (the fuse) in 21; 15 (which gap matters) in 3; 23 (dig clay out
again) in 9 and 22. The other 23 go.

**Why the tests did not see it.** They proved that a script wins and that mashing loses. They never asked whether a
different ORDER also wins. The new tool does exactly that (section 9).

## 2. The rules of the new simulation

The exact text is the reference program (`console/tests/steamworks_ref/sim.js`, integer only, no random numbers, fixed scan
orders). The cart must give the same grid, step by step. In words:

**Time.** One step = 2 ticks, so 30 steps a second. Tick 1: heat, reactions, gas, bodies, plugs, goals. Tick 2: solver, falling.
Player actions take effect before tick 1.

**Cells** (52 x 42, as today).

| Letter | Cell | Behaviour |
|---|---|---|
| ` ` | empty | holds gas: air units and steam units; 64 units = one cell of air at rest |
| `#` | stone | |
| `:` | sandstone | can be dug |
| `c` | clay | can be placed and dug; bursts |
| `o` | obsidian | holds any pressure |
| `A` `B` `C` | valve gates | each gate of a letter flips its own state, so one valve can open one gate and shut another |
| `=` | copper (new) | a connected group is HOT when it touches lava or burning oil, else COLD when it touches water |
| `%` | grate (new) | leads outside: a gas space that touches it has pressure 0, liquid that enters is lost |
| `x` | brick (new) | cannot be dug, bursts like clay |
| `T` | wheel (new meaning of the turbine) | wall; from its number on it lets steam through and counts it |
| `~` `L` `O` `*` | water, lava, oil, burning oil | |
| `s` `!` | map only: steam at rest, bottled steam | |

**Gas.** Every connected empty space has V cells, A air and S steam. Pressure = 10 * ((A + S) / (64 V) - 1), counted in cells
of water; the lowest possible value is -10 (vacuum). A space with a grate is always at 0: too much gas leaves (air first,
then steam), too little is filled up with air. Gas is spread evenly over its space every step.

**Heat.** A contact is one side of a hot copper cell, or of a burning oil cell, that touches water. Each contact makes 10 units
of steam a step above that column of liquid; 640 units use up one water cell (one water = 10 cells of steam). Under a ceiling
the heat is saved until it makes a whole cell. Boiling stops at pressure 40. Each side of a cold copper cell takes up to 40
units of steam a step; 640 units drip as one water cell. Burning oil lasts 60 steps, lights its neighbours every 8 steps and
leaves 320 units of air.

**Reactions.** Lava beside water: the lava cell turns to obsidian, the water cell to 640 units of steam (at most 4 a step). Lava
beside oil: the oil burns.

**Liquid bodies.** Connected water, oil and burning oil are one body; lava is its own. Up to 2 times a step (lava: once every
second step) one cell moves from the highest source to the lowest sink of the body, where "high" = height + pressure of the gas
that touches it. Lava counts its height double. A move needs a difference of one cell, and it must still be downhill with
the pressures it leaves behind; that second test keeps small spaces calm. In a body with water and oil, what comes out is what
stands at the mouth, and each border on the way moves by one cell.

**Falling.** Straight down, else diagonally past a free side cell; walls may be one cell thick. A column in a passage of 1 or 2
cells is held when no gas can follow it from above, or when the pressure below carries it; in a wider opening liquid falls and
gas bubbles up. A closed space of 6 cells or fewer always rises as a bubble. A column that leaves one gas space for another
drops as a whole and takes no gas with it. A surface cell on a floor runs to the nearest way down within 16 cells, so thin
films drain.

**Plugs.** Each straight run of clay or brick with gas, liquid or a grate at both ends holds 5 for each cell of length: one
lump across a pipe holds 10, two hold 20. From 70% on it trembles; above 100% for half a second the whole plug bursts. Clay that
bursts is lost.

**Goals.** Cells of water, lava or oil in a basin; turns of a wheel. All goals must hold together for 2 seconds.

**Stability and cost.** Rest is exact: a settled chamber does not change at all, so its step can be skipped. Over all
solutions there are at most 131 runs of open cells, 71 edge cells, 14 bodies and 13 gas spaces, so the cost is reading the
grid, not solving. Aim: under 500,000 units in the worst tick together with drawing (section 10).

**Physics that came for free** and may be used later: siphons (they work, but filling one depends on details that a player
cannot see, so no chamber needs one), air locks, two liquids in one pipe.

## 3. Principles of the chambers

- One new truth per chamber, taught where a mistake is cheap, needed again later in company.
- Nothing moves before the first action. Thinking is free.
- The machine is a cross-section with few parts: pipes 2 cells wide, rooms 6 or more, lava tanks always over their hearth.
- The obvious first try fails for a reason that is visible in the picture.
- 5 to 20 seconds of running time for a solution; a retry costs one button.
- No exact timing, with one marked exception (chamber 15, a window of about 1.5 seconds).
- Seven chambers are drawn mirrored so that the fire is not always on the left.

## 4. The chambers

Maps use the letters of section 2 and are exact (a program read them back and got the same start).
Dig spots name the centre of the 3 x 3 brush, clay spots the upper left cell of the 2 x 2 lump. In solutions a number is a wait in
steps, `rest` waits until nothing moves, `g0` until goal 1 is met. The names of the maps in code are the ids in the reference.

### 4.1 The curve

| # | Chamber | Kind of decision | Decision | Difficulty | Par | Random plays that win |
|---|---|---|---|---|---|---|
| | **Act: COLD IRON** | | | | | |
| 1 | FIRST CUT (breather) | breather | Which of two sandstone plugs opens the right way out? | 1 | 1 | 17% |
| 2 | STUCK TANK | choice | Two digs, three plugs: the floor plug alone is not enough, and only one roof plug lets air in. | 2 | 2 | 46% |
| 3 | LEVEL BEST | choice | Three open pipe ends, two lumps of clay: which end may stay open? | 3 | 3 | 8% |
| 4 | COLD PRESSURE | order | Which valve first? Closing the vent costs nothing before, and everything after. | 4 | 2 | 7% |
| | **Act: FIRST STEAM** | | | | | |
| 5 | EASY WAY OUT | choice | Where does the only lump go: into the low side pipe or the high one? | 3 | 2 | 36% |
| 6 | SMALL ROOM | choice | One lump, two openings: the open pipe end above the basin, or the neck to the empty attic? | 4 | 2 | 36% |
| 7 | THIN CLAY | scarce clay | Three lumps for two openings: which one gets two? | 5 | 4 | 9% |
| 8 | TOP UP FIRST | order, one valve twice | When to fill, and what must happen before the fire? | 5 | 3 | 13% |
| | **Act: FIRE AND STONE** | | | | | |
| 9 | WHISTLE STOP | chain, order | The wheel lets steam go from pressure 8 on, the water needs 14 to 18. Which goal first? | 5 | 4 | 14% |
| 10 | SKIM THE OIL | choice | Three plugs in the side of the tank, one dig: at which height do you tap it? | 4 | 2 | 33% |
| 11 | ONE BANG | order, fuel or stock | How much oil goes down, and what must be shut before the spark? | 6 | 3 | 29% |
| 12 | WATER LOCK | scarce water, two uses | 30 cells of spare water: pour them into the basin (30 of 31!) or into the bend of the leaking pipe? | 6 | 2 | 40% |
| 13 | STONE SEAL | scarce clay, order | Three openings, one lump. One is harmless, one can be closed with something else. | 6 | 3 | 13% |
| 14 | HEAVY FIRST | order | One bottle, three jobs. In which order? | 7 | 3 | 16% |
| | **Act: THE COLD SIDE** | | | | | |
| 15 | WHAT GOES UP | timing | When to shut the door? | 5 | 2 | 2% |
| 16 | THE STILL | order, scarce water | One tank, two outlets at different heights, and one hole to close: the one on the water road or the wide one in the gallery? | 6 | 4 | 8% |
| 17 | THE LONG STRAW | order | There is nothing to push the well water with. What can pull it? | 7 | 3 | 22% |
| 18 | PULL, THEN PUSH | chain | Suction lifts 10 at most, the basin is higher. How do you split the way? | 7 | 3 | 29% |
| | **Act: THE GREAT ENGINE** | | | | | |
| 19 | ONE FIRE | chain, scarce fire | One helping of lava, two kettles. When may it fall to the second one? | 8 | 3 | 2% |
| 20 | COLD FORGE | chain, scarce clay | Two vents, three lumps, and one valve that starts everything. Which vent carries more? | 8 | 4 | 27% |
| 21 | LONG FUSE (breather) | breather | Where do you cut the fuse? | 3 | 2 | 13% |
| 22 | THE GREAT ENGINE | chain, order, scarce clay | Five moves, two strokes, two goals at different pressures, and an old plug that is too thin. | 9 | 5 | 4% |

"Random plays that win" is the explorer: it plays every order of every valve, dig and clay spot (valves up to twice, short and
long waits) up to a depth of about the solution plus one. For chambers with one choice out of two or three the share cannot be
lower than that choice; what counts is that no chamber is won by an order that the player did not have to think about.

### 4.2 The chambers

#### 1. FIRST CUT (breather)

Goal: 80 water in the basin. The player has: 2 digs. Difficulty 1.

```
    0123456789012345678901234567890123456789012345678901
 0  ####################################################
 1  ####%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%%####
 2  ####              ##################################
 3  ####              ##################################
 4  ####              ##################################
 5  ####              ##################################
 6  ####~~~~~~~~~~~~~~##################################
 7  ####~~~~~~~~~~~~~~##################################
 8  ####~~~~~~~~~~~~~~##################################
 9  ####~~~~~~~~~~~~~~##################################
10  ####~~~~~~~~~~~~~~##################################
11  ####~~~~~~~~~~~~~~##################################
12  ####~~~~~~~~~~~~~~##################################
13  ####~~~~~~~~~~~~~~##################################
14  #####::########::###################################
15  #####::########::###################################
16  #####::########::###################################
17  #####  ########  ###################################
18  #####  ########  ###################################
19  #####  ########  ###################################
20  #####  ########  ###################################
21  #####  ########  ###################################
22  #####  ########  ###################################
23  #####  ########  ###################################
24  #####  ########  ###################################
25  #####  ########                #####################
26  #####  ########                #####################
27  #####  ######################  #######%%############
28  #####  ###################              ############
29  #####  ###################              ############
30  #####  ###################              ############
31  #####%%###################              ############
32  ##########################              ############
33  ##########################              ############
34  ##########################              ############
35  ##########################              ############
36  ##########################              ############
37  ##########################              ############
38  ####################################################
```

Rows not shown are stone. Gates none. Goals W 26,28 14x10 >= 80. Clay 0. Digs 2.

Spots: `left` = dig at (6,15), `right` = dig at (16,15).

- **Decision.** Which of two sandstone plugs opens the right way out?
- **Aha.** A grate leads outside: what falls in is gone.
- **Solution** (`right`; on the prototype W 112/80 after 4 s):
  1. Dig the right plug. All 112 cells run down the duct into the basin.
- **Obvious first try.** Dig the left plug because it is nearest to the edge: the water falls straight into the grate: 0 of 80.
- **Par.** 1 move; clean run: at most 2 cells lost.
- **Teaches.** Digging, grates, take back.
- **Hints.** 1: "FOLLOW BOTH PIPES WITH YOUR EYES" 2: "A GRATE LEADS OUTSIDE"

#### 2. STUCK TANK

Goal: 84 water in the basin. The player has: 2 digs for 3 plugs. Difficulty 2.

```
    0123456789012345678901234567890123456789012345678901
 1  ####################################################
 2  ########################################%%##########
 3  ########################################  ##########
 4  ########################################  ##########
 5  ########################################  ##########
 6  ########################################  ##########
 7  ########################################  ##########
 8  ########################################  ##########
 9  ###########            #################  ##########
10  ###########            #################  ##########
11  ###########            #################  ##########
12  ###########            #########          ##########
13  ###########            #########          ##########
14  #################::#############::##################
15  #################::#############::##################
16  #################::#############::##################
17  ############                          ##############
18  ############~~~~~~~~~~~~~~~~~~~~~~~~~~##############
19  ############~~~~~~~~~~~~~~~~~~~~~~~~~~##############
20  ############~~~~~~~~~~~~~~~~~~~~~~~~~~##############
21  ############~~~~~~~~~~~~~~~~~~~~~~~~~~##############
22  ############~~~~~~~~~~~~~~~~~~~~~~~~~~##############
23  ########################::##########################
24  ########################::##########################
25  ################                      %#############
26  ################                      %#############
27  ################                  ##################
28  ################                  ##################
29  ################                  ##################
30  ################                  ##################
31  ################                  ##################
32  ################                  ##################
33  ################                  ##################
34  ################                  ##################
35  ################                  ##################
36  ####################################################
```

Rows not shown are stone. Gates none. Goals W 16,25 18x11 >= 84. Clay 0. Digs 2.

Spots: `floor` = dig at (24,23), `roofL` = dig at (18,15), `roofR` = dig at (33,15).

- **Decision.** Two digs, three plugs: the floor plug alone is not enough, and only one roof plug lets air in.
- **Aha.** Water only runs out of a closed tank when air can get in. A closed pocket is not "outside".
- **Solution** (`floor rest roofR`; on the prototype W 130/84 after 4 s):
  1. Dig the floor plug. 30 cells run out, then it stops: the gauge in the tank shows suction.
  2. Dig the RIGHT roof plug: its duct ends at a grate. The rest runs out.
- **Obvious first try.** Dig the floor, then the nearest roof plug (left): the pocket above it is closed. Its air stretches a little and the flow stops again at 61 of 84, pressure -4.
- **Par.** 2 moves; clean run: at most 2 cells lost.
- **Teaches.** Suction; reading whether a space is open or closed. Everything later rests on this.
- **Hints.** 1: "WHY DOES THE WATER STOP?" 2: "AIR MUST GET IN FROM OUTSIDE"

#### 3. LEVEL BEST

Goal: 21 water in the right basin. The player has: 2 lumps of clay, valve A. Difficulty 3.

```
    0123456789012345678901234567890123456789012345678901
 1  ####################################################
 2  ##%%%%%%%%%%%%%%%###################################
 3  ##               ###################################
 4  ##               ###################################
 5  ##               ###     ##################%%%%%%###
 6  ##               ###     ##################      ###
 7  ##~~~~~~~~~~~~~~~###  ## ##################      ###
 8  ##~~~~~~~~~~~~~~~###  ## ##################      ###
 9  ##~~~~~~~~~~~~~~~###  ##%##################      ###
10  ##~~~~~~~~~~~~~~~###  #####################      ###
11  ##~~~~~~~~~~~~~~~###  #####################      ###
12  ##~~~~~~~~~~~~~~~###  #####################      ###
13  ##~~~~~~~~~~~~~~~###  #####################      ###
14  ##~~~~~~~~~~~~~~~###  ############     ####      ###
15  ##~~~~~~~~~~~~~~~###  ############     ####      ###
16  ##~~~~~~~~~~~~~~~###  ############  ## ####      ###
17  ##~~~~~~~~~~~~~~~###  ############  ## ######  #####
18  ##~~~~~~~~~~~~~~~###  ############  ##%######  #####
19  ##~~~~~~~~~~~~~~~###  ############  #########  #####
20  ##~~~~~~~~~~~~~~~###  #####     ##  #########  #####
21  ##~~~~~~~~~~~~~~~###  #####     ##  #########  #####
22  ##~~~~~~~~~~~~~~~###  #####  ## ##  #########  #####
23  ##~~~~~~~~~~~~~~~###  #####  ## ##  #########  #####
24  ##~~~~~~~~~~~~~~~###~~#####~~##%##~~#########~~#####
25  ##~~~~~~~~~~~~~~~###~~#####~~#####~~#########~~#####
26  ##~~~~~~~~~~~~~~~###~~#####~~#####~~#########~~#####
27  ##~~~~~~~~~~~~~~~###~~#####~~#####~~#########~~#####
28  ##~~~~~~~~~~~~~~~###~~#####~~#####~~#########~~#####
29  ##~~~~~~~~~~~~~~~AA~~~~~~~~~~~~~~~~~~~~~~~~~~~~#####
30  ##~~~~~~~~~~~~~~~AA~~~~~~~~~~~~~~~~~~~~~~~~~~~~#####
31  ####################################################
```

Rows not shown are stone. Gates A 17,29 2x2 shut. Goals W 43,6 6x11 >= 21. Clay 8. Digs 0.

Spots: `one` = clay at (22,5), `two` = clay at (29,20), `three` = clay at (36,15).

- **Decision.** Three open pipe ends, two lumps of clay: which end may stay open?
- **Aha.** Water stands equally high in all pipes. An end above the final water line never leaks.
- **Solution** (`two three A`; on the prototype W 24/21 after 4 s):
  1. Clay on the middle pipe (low end).
  2. Clay on the third pipe (its end lies just below the line).
  3. Open A. All pipes rise to the same height; the first pipe stays dry at its mouth.
- **Obvious first try.** Plug the first two pipes from the left: the third one drains everything down to its own mouth: 2 of 21.
- **Other traps.** Plug the two tall ones: the low one drains the tank: 0 of 21.
- **Par.** 3 moves; clean run: at most 5 cells lost.
- **Teaches.** Reading heights; the lift line drawn in every pipe.
- **Hints.** 1: "HOW HIGH WILL THE WATER STAND?" 2: "ABOVE THE WATER LINE NOTHING LEAKS"

#### 4. COLD PRESSURE

Goal: 12 water in the high basin, above the tank it comes from. The player has: valves A and B. Difficulty 4.

```
    0123456789012345678901234567890123456789012345678901
 2  ####################################################
 3  ##%%%%%%%%%%%%%%%%%%%%%%%%##################%%%%%%##
 4  ##                        ################        ##
 5  ##                        ################        ##
 6  ##                        ################  #     ##
 7  ##                        ################  #     ##
 8  ##                        ################  #     ##
 9  ##~~~~~~~~~~~~~~~~~~~~~~~~################  #     ##
10  ##~~~~~~~~~~~~~~~~~~~~~~~~################  #     ##
11  ##~~~~~~~~~~~~~~~~~~~~~~~~#             ##  #     ##
12  ##~~~~~~~~~~~~~~~~~~~~~~~~#             ##  ########
13  ##~~~~~~~~~~~~~~~~~~~~~~~~#  ##~~~~~~~~~##~~########
14  ##~~~~~~~~~~~~~~~~~~~~~~~~#  ##~~~~~~~~~##~~########
15  ##~~~~~~~~~~~~~~~~~~~~~~~~#  ##~~~~~~~~~##~~########
16  ####AA#####################  ##~~~~~~~~~##~~########
17  ####AA#####################  ##~~~~~~~~~##~~########
18  ####  #####################  ##~~~~~~~~~##~~########
19  ####  #####################  ##~~~~~~~~~~~~~########
20  ####  #####################  ##~~~~~~~~~~~~~########
21  ####  #####################  #######################
22  ####  #####################  #######################
23  ####  #################%%##  #######################
24  ####  #################  ##  #######################
25  ####  #################  ##  #######################
26  ####  #################  ##  #######################
27  ####  #################  ##  #######################
28  ####  #################  ##  #######################
29  ##                           #######################
30  ##                           #######################
31  ##                ##################################
32  ##                ##################################
33  ##                ##################################
34  ##                ##################################
35  ##                ##################################
36  ##                ##################################
37  ##                ##################################
38  ####################################################
```

Rows not shown are stone. Gates A 4,16 2x2 shut; B 23,27 2x2 open. Goals W 45,6 5x6 >= 12. Clay 0. Digs 0.

- **Decision.** Which valve first? Closing the vent costs nothing before, and everything after.
- **Aha.** Falling water squeezes air, and squeezed air pushes: pressure without fire. The basin lies higher than the tank.
- **Solution** (`B A`; on the prototype W 17/12 after 4 s):
  1. Shut the vent B.
  2. Open A. The cellar fills, its air is pressed together and lifts the water of the small vessel over the lip.
- **Obvious first try.** Open A and watch: the air leaves through the vent, the cellar fills for nothing: 0 of 12.
- **Other traps.** Open A, then shut B: too late, the fall of the water is used up: 0 of 12.
- **Par.** 2 moves; clean run: at most 2 cells lost.
- **Teaches.** Pressure, the gauge, closed spaces. The same idea returns with lava in chamber 20.
- **Hints.** 1: "WHERE DOES THE AIR GO?" 2: "A CLOSED SPACE PUSHES BACK"

#### 5. EASY WAY OUT

Goal: 24 water in the high basin. The player has: 1 lump, valve B. Difficulty 3.

```
    0123456789012345678901234567890123456789012345678901
 6  ####################################################
 7  #######%%%%#########################################
 8  #######    #########################################
 9  #######LLLL#########################################
10  #######LLLL###########################%%%%%%%%######
11  #######LLLL#####################              ######
12  #######LLLL#####################              ######
13  #######LLLL#####################  ####        ######
14  #######BBBB#####################  ####        ######
15  #######BBBB#####################  ####        ######
16  #######    #####################  ####        ######
17  #######    #####################  ####        ######
18  #######    #####################  ##################
19  #######    #####################         ###########
20  #######    #              ######         ###########
21  #######    #              ######  #####  ###########
22  #######    #              ######  #####  ###########
23  #######    #~~~~~~~~~~~~~~######~~#####  ###########
24  #######    =~~~~~~~~~~~~~~######~~#####  ###########
25  #######    =~~~~~~~~~~~~~~######~~#####%%###########
26  #######    =~~~~~~~~~~~~~~######~~##################
27  #######    =~~~~~~~~~~~~~~######~~##################
28  #######    =~~~~~~~~~~~~~~######~~##################
29  #######    =~~~~~~~~~~~~~~######~~##################
30  ###########========#####~~~~~~~~~~##################
31  ########################~~~~~~~~~~##################
32  ####################################################
```

Rows not shown are stone. Gates B 7,14 4x2 shut. Goals W 38,13 8x5 >= 24. Clay 4. Digs 0.

Spots: `side` = clay at (35,19), `top` = clay at (35,11).

- **Decision.** Where does the only lump go: into the low side pipe or the high one?
- **Aha.** Pressure takes the lowest way out.
- **Solution** (`side B`; on the prototype W 32/24 after 8 s):
  1. Clay into the low side pipe.
  2. B: lava runs down beside the copper wall, the water boils, steam presses the water up into the basin.
- **Obvious first try.** Open B at once: the water rises only as far as the side pipe and all goes down its grate: 0 of 24.
- **Other traps.** Clay in the upper pipe, because there the water must not escape: the same loss, and the basin is closed as well: 0 of 24.
- **Par.** 2 moves; clean run: at most 2 cells lost.
- **Teaches.** Boiling, copper, first look at the lift line climbing.
- **Hints.** 1: "WHICH PIPE DOES WATER REACH FIRST?" 2: "PRESSURE TAKES THE LOWEST WAY OUT"

#### 6. SMALL ROOM

Goal: 22 water in the basin. The player has: 1 lump, valve B. Difficulty 4.

```
    0123456789012345678901234567890123456789012345678901
 7  ####################################################
 8  ##########################           ###############
 9  #############%%###########           ##%%%%#########
10  #############  ###########           ##    #########
11  #############  ###########           ##LLLL#########
12  ##############      ######           ##LLLL#########
13  ##############      ######           ##LLLL#########
14  ##################  ######           ##LLLL#########
15  ##################  ######           ##LLLL#########
16  ##################  ######           ##BBBB#########
17  ##################  ######           ##BBBB#########
18  ##################  ######           ##    #########
19  ##################  ######           ##    #########
20  ######%%%%########  ######           ##    #########
21  ######              ######           ##    #########
22  ######              ###########  ######    #########
23  ######        ####  ###########  ######    #########
24  ######        ####  ###########  ######    #########
25  ######        ####  ###########  ######    #########
26  ######        ####  ######            #    #########
27  ##################~~######~~~~~~~~~~~~=    #########
28  ##################~~######~~~~~~~~~~~~=    #########
29  ##################~~######~~~~~~~~~~~~=    #########
30  ##################~~######~~~~~~~~~~~~=    #########
31  ##################~~~~~~~~~~###========#############
32  ##################~~~~~~~~~~########################
33  ####################################################
```

Rows not shown are stone. Gates B 39,16 4x2 shut. Goals W 6,23 8x4 >= 22. Clay 4. Digs 0.

Spots: `neck` = clay at (31,23), `open` = clay at (15,12).

- **Decision.** One lump, two openings: the open pipe end above the basin, or the neck to the empty attic?
- **Aha.** A small space builds pressure fast. The attic is not a leak, but it swallows the steam.
- **Solution** (`neck B`; on the prototype W 31/22 after 5 s):
  1. Clay into the neck under the attic.
  2. B. The small steam space reaches pressure 9 with only a few cells of water.
- **Obvious first try.** B at once: the steam has to fill the attic too; the kettle is dry before the basin is full: 13 of 22.
- **Other traps.** Clay on the open pipe end (it looks like a leak): that end lies above the lip and never leaks (chamber 3); the attic still eats the steam: 13 of 22.
- **Par.** 2 moves; clean run: at most 2 cells lost.
- **Teaches.** Pressure = steam / space. Combines with chamber 3.
- **Hints.** 1: "HOW MUCH ROOM MUST THE STEAM FILL?" 2: "SMALL SPACE, HIGH PRESSURE"

#### 7. THIN CLAY

Goal: 20 water in the basin. The player has: 3 lumps, valve B. Difficulty 5.

```
    0123456789012345678901234567890123456789012345678901
 6  ####################################################
 7  #######%%%%#########################################
 8  #######    #########################################
 9  #######LLLL###########################%%%%%%%%######
10  #######LLLL#######%%############              ######
11  #######LLLL#######  ############              ######
12  #######LLLL#######  ############  ####        ######
13  #######LLLL#######  ############  ####        ######
14  #######BBBB#######  ############  ####        ######
15  #######BBBB#######  ############  ####        ######
16  #######    #######  ############  ##################
17  #######    #######  ############          ##########
18  #######    #######  ############          ##########
19  #######    #######  ############  ######  ##########
20  #######    #######  ############  ######  ##########
21  #######    #              ######  ######  ##########
22  #######    #              ######  ######  ##########
23  #######    #~~~~~~~~~~~~~~######~~######%%##########
24  #######    =~~~~~~~~~~~~~~######~~##################
25  #######    =~~~~~~~~~~~~~~######~~##################
26  #######    =~~~~~~~~~~~~~~######~~##################
27  #######    =~~~~~~~~~~~~~~######~~##################
28  #######    =~~~~~~~~~~~~~~######~~##################
29  #######    =~~~~~~~~~~~~~~######~~##################
30  ###########========#####~~~~~~~~~~##################
31  ########################~~~~~~~~~~##################
32  ####################################################
```

Rows not shown are stone. Gates B 7,14 4x2 shut. Goals W 38,12 8x4 >= 20. Clay 12. Digs 0.

Spots: `vent1` = clay at (18,17), `vent2` = clay at (18,15), `side1` = clay at (34,17), `side2` = clay at (36,17).

- **Decision.** Three lumps for two openings: which one gets two?
- **Aha.** Clay holds 5 for each cell of thickness. The roof vent carries the whole pressure (up to 18), the side pipe only what is left above the water (about 9).
- **Solution** (`vent1 vent2 side1 B`; on the prototype W 32/20 after 8 s):
  1. Two lumps on top of each other in the roof vent (holds 20).
  2. One lump in the side pipe (holds 10).
  3. B.
- **Obvious first try.** Two lumps for the pipe that has water in it, one for the vent: the vent plug trembles at 7, bursts just above 10, the steam is gone: 0 of 20.
- **Other traps.** One lump each and light it: the same burst; a lump in hand does not help any more. Adding the third lump after the burst: the water has already gone down and the space is larger.
- **Par.** 4 moves; clean run: at most 2 cells lost.
- **Teaches.** Trembling clay, numbers on plugs. Used in 9, 13, 20 and 22.
- **Hints.** 1: "WHICH PLUG MUST HOLD MORE?" 2: "ONE LUMP HOLDS 10. WHAT DOES IT BEAR?"

#### 8. TOP UP FIRST

Goal: 16 water in the basin. The player has: valves A and B. Difficulty 5.

```
    0123456789012345678901234567890123456789012345678901
 7  ####################################################
 8  #####################################%%%%###########
 9  ####%%%%%%%%#########################    ###########
10  ####              ###################LLLL###########
11  ####              ###################LLLL###########
12  ####        ####  ###################LLLL###########
13  ####        ####  ####%%%%%%%%%%%%###LLLL###########
14  ####        ####  ####~~~~~~~~~~~~###LLLL###########
15  ####        ####  ####~~~~~~~~~~~~###BBBB###########
16  ################  ####~~~~~~~~~~~~###BBBB###########
17  ################  ####~~~~~~~~~~~~###    ###########
18  ################  ####~~~~~~~~~~~~###    ###########
19  ################  ####~~~~~~~~~~~~###    ###########
20  ################  ####~~~~~~~~~~~~###    ###########
21  ################  ############AA#####    ###########
22  ################  ############AA#####    ###########
23  ################  ############  #####    ###########
24  ################  ######            #    ###########
25  ################  ######            =    ###########
26  ################~~######~~~~~~~~~~~~=    ###########
27  ################~~######~~~~~~~~~~~~=    ###########
28  ################~~######~~~~~~~~~~~~=    ###########
29  ################~~~~~~~~~~###========###############
30  ################~~~~~~~~~~##########################
31  ####################################################
```

Rows not shown are stone. Gates B 37,15 4x2 shut; A 30,21 2x2 shut. Goals W 4,12 8x4 >= 16. Clay 0. Digs 0.

- **Decision.** When to fill, and what must happen before the fire?
- **Aha.** A valve you opened must be shut again: the feed pipe is also a way out.
- **Solution** (`A 60 A B`; on the prototype W 23/16 after 7 s):
  1. Open A until the kettle stands high.
  2. Shut A.
  3. B.
- **Obvious first try.** B first, the kettle has some water: too little: it boils dry at pressure 14, 0 of 16.
- **Other traps.** B, then A when the water gets low: the tank stands only 12 high; the steam holds its water up and then blows through the feed: 0 of 16. A, then B, without shutting A: the steam pushes the water back up into the tank: the gauge stops at the height of the tank, 0 of 16.
- **Par.** 3 moves; clean run: at most 2 cells lost.
- **Teaches.** A column of water holds only as much pressure as it is high. Basis of 11, 12, 18.
- **Hints.** 1: "IS THERE ENOUGH WATER TO BOIL?" 2: "THE FEED PIPE IS ALSO A WAY OUT"

#### 9. WHISTLE STOP

Goal: 18 water in the basin and 30 turns of the wheel. The player has: 2 lumps, free digging, valve B. Difficulty 5.

```
    0123456789012345678901234567890123456789012345678901
 8  ####################################################
 9  ######%%%%%%%%#########################%%%%#########
10  ######              #######TTTTTTTT####    #########
11  ######              #######TTTTTTTT####LLLL#########
12  ######        ####  ######          ###LLLL#########
13  ######        ####  ######          ###LLLL#########
14  ######        ####  ######          ###LLLL#########
15  ######        ####  ######          ###LLLL#########
16  ##################  ######          ###BBBB#########
17  ##################  ##########  #######BBBB#########
18  ##################  ##########  #######    #########
19  ##################  ##########  #######    #########
20  ##################  ##########  #######    #########
21  ##################  ##########  #######    #########
22  ##################  ######            #    #########
23  ##################  ######            #    #########
24  ##################~~######~~~~~~~~~~~~#    #########
25  ##################~~######~~~~~~~~~~~~=    #########
26  ##################~~######~~~~~~~~~~~~=    #########
27  ##################~~######~~~~~~~~~~~~=    #########
28  ##################~~######~~~~~~~~~~~~=    #########
29  ##################~~######~~~~~~~~~~~~=    #########
30  ##################~~~~~~~~~~###========#############
31  ##################~~~~~~~~~~########################
32  ####################################################
```

Rows not shown are stone. Gates B 39,16 4x2 shut. Goals T 27,10 8x2 >= 30 from pressure 8; W 6,12 8x4 >= 18. Clay 8. Digs free.

Spots: `neck1` = clay at (30,20), `neck2` = clay at (30,18), `digNeck` = dig at (31,20), `digNeck2` = dig at (31,18).

- **Decision.** The wheel lets steam go from pressure 8 on, the water needs 14 to 18. Which goal first?
- **Aha.** A wheel is a hole that opens at its number. Shut it off, do the heavy work, then open it: the pressure is still there.
- **Solution** (`neck1 neck2 B g1 digNeck`; on the prototype T 160/30, W 18/18 after 9 s):
  1. Two lumps in the neck under the wheel room.
  2. B, wait until the basin is full.
  3. Dig the clay out: the wheel spins at once.
- **Obvious first try.** B at once: the wheel turns, good: the pressure never gets above 8; the wheel eats all the water: wheel done, basin 0 of 18.
- **Other traps.** One lump in the neck: it bursts at 10, the same end.
- **Par.** 4 moves; clean run: at most 2 cells lost.
- **Teaches.** Several goals at different pressures; digging clay out as a move.
- **Hints.** 1: "WHAT DOES THE GAUGE STOP AT?" 2: "THE WHEEL IS A HOLE FROM 8 UP"

#### 10. SKIM THE OIL

Goal: 28 oil in the cup. The player has: 1 dig, valve B. Difficulty 4.

```
    0123456789012345678901234567890123456789012345678901
 5  ####################################################
 6  #########%%%%#######################################
 7  #########    #######################################
 8  #########LLLL#######################################
 9  #########LLLL#######################%%%%%%%%########
10  #########LLLL#################              %#######
11  #########LLLL#################              %#######
12  #########LLLL#################  ####        ########
13  #########BBBB#################  ####        ########
14  #########BBBB#################  ####        ########
15  #########    #################  ####        ########
16  #########    #################  ####################
17  #########    #################  ####################
18  #########    #              ##  ####################
19  #########    #OOOOOOOOOOOOOO::  ####################
20  #########    #OOOOOOOOOOOOOO::  ####################
21  #########    #OOOOOOOOOOOOOO##  ####################
22  #########    #OOOOOOOOOOOOOO##  ####################
23  #########    #OOOOOOOOOOOOOO::  ####################
24  #########    #~~~~~~~~~~~~~~::  ####################
25  #########    =~~~~~~~~~~~~~~##  ####################
26  #########    =~~~~~~~~~~~~~~##  ####################
27  #########    =~~~~~~~~~~~~~~##  ####################
28  #########    =~~~~~~~~~~~~~~::  ####################
29  #########    =~~~~~~~~~~~~~~::  ####################
30  #############========###############################
31  ####################################################
```

Rows not shown are stone. Gates B 9,13 4x2 shut. Goals O 36,12 8x4 >= 28. Clay 0. Digs 1.

Spots: `top` = dig at (29,19), `mid` = dig at (29,24), `low` = dig at (29,29).

- **Decision.** Three plugs in the side of the tank, one dig: at which height do you tap it?
- **Aha.** Steam pushes out whatever stands at the mouth of the pipe. Tap the border between oil and water.
- **Solution** (`mid B`; on the prototype O 32/28 after 7 s):
  1. Dig the middle plug (on the border).
  2. B. The steam presses the oil layer down and out.
- **Obvious first try.** Dig the top plug: the oil is on top: it is level with the surface; as soon as the oil sinks a little, the steam leaves through the pipe: 0 of 28.
- **Other traps.** Dig the bottom plug: it empties everything: the water comes first and fills the cup: 11 of 28.
- **Par.** 2 moves; clean run: at most 2 cells lost.
- **Teaches.** Oil floats; layers; order in a pipe.
- **Hints.** 1: "WHAT STANDS AT EACH PLUG?" 2: "STEAM PUSHES FROM ABOVE"

#### 11. ONE BANG

Goal: 20 water in the blast room and 30 oil left in the tank. The player has: valves A and B. Difficulty 6.

```
    0123456789012345678901234567890123456789012345678901
 2  ####################################################
 3  ##############################%%%%%%%%%%%%##########
 4  ##############################            ##########
 5  ##############################            ##########
 6  ##############################OOOOOOOOOOOO##########
 7  ##############################OOOOOOOOOOOO##########
 8  ##########################  AAOOOOOOOOOOOO##########
 9  ##########################  AAOOOOOOOOOOOO##########
10  ##########################  ##OOOOOOOOOOOO##########
11  ##########################  ##OOOOOOOOOOOO##########
12  ##########################  ##OOOOOOOOOOOO##########
13  #######%%%%%%%%%%####   ##  ########################
14  #######          ####LLL##  ########################
15  #######          ####BBB##  ########################
16  #######~~~~~~~~~~####BBB##  ########################
17  #######~~~~~~~~~~####   ##  ########################
18  #######~~~~~~~~~~###          ######################
19  #######~~~~~~~~~~###          ######################
20  #######~~~~~~~~~~xxx          ######################
21  #######~~~~~~~~~~xxx          ######################
22  ####################          ######################
23  ####################OOOOOOOOOO######################
24  ####################################################
```

Rows not shown are stone. Gates A 28,8 2x2 shut; B 21,15 3x2 shut. Goals W 20,18 10x6 >= 20; O 30,10 12x3 >= 30. Clay 0. Digs 0.

- **Decision.** How much oil goes down, and what must be shut before the spark?
- **Aha.** Oil burns once and pushes hard, but only in a closed room. One row is not enough for three bricks.
- **Solution** (`A 60 A B`; on the prototype W 22/20, O 36/30 after 9 s):
  1. Open A: the oil above the sill runs into the blast room, the rest stays.
  2. Shut A.
  3. B: three drops of lava. The room burns, the pressure passes 15, the bricks go, the water comes in.
- **Obvious first try.** Spark at once: one row of oil makes pressure 4: the bricks do not even tremble.
- **Other traps.** A, then B, A still open: the pressure leaves through the open pipe.
- **Par.** 3 moves; clean run: at most 2 cells lost.
- **Teaches.** Fire as a single push; bricks as a pressure lock. The fuse returns in 21.
- **Hints.** 1: "IS THAT ENOUGH OIL FOR THREE BRICKS?" 2: "A BANG NEEDS A CLOSED ROOM"

#### 12. WATER LOCK

Goal: 31 water in the basin. The player has: 1 dig, valve B. Difficulty 6.

```
    0123456789012345678901234567890123456789012345678901
 2  ####################################################
 3  ########%%%%%%%%%%##################################
 4  ########          ##################################
 5  ########~~~~~~~~~~##################################
 6  ########~~~~~~~~~~::                       #########
 7  ########~~~~~~~~~~::                       #########
 8  ############:############################  #########
 9  ############:############################  #########
10  ############ ############################  #########
11  ############ ############################  #%%%%%%##
12  ############ ########################             ##
13  ############ ########################             ##
14  ############ ########################  ##         ##
15  ############ ########################  ##         ##
16  #########%   ########################  ##         ##
17  ############ #####           ########  ##         ##
18  ############ ##### ######### ########  ##         ##
19  ############ ##### ######### ########  #############
20  ############ ##### ###%%%%#         #  #############
21  ############ ##### ###    #         #  #%###########
22  ############ ##### ###LLLL#         #  # ###########
23  ############ ##### ###LLLL#~~~~~~~~~#~~# ###########
24  ############ ##### ###LLLL#~~~~~~~~~#~~# ###########
25  ############ ##### ####BB##~~~~~~~~~#~~# ###########
26  ############ ##### ####BB##~~~~~~~~~#~~# ###########
27  ############ ##### ####  ##~~~~~~~~~~~~# ###########
28  ############ ##### ####  ##~~~~~~~~~~~~# ###########
29  ############ ##### ####  ##========##### ###########
30  ############ ##### ####                  ###########
31  ############ ##### #################################
32  ############ ##### #################################
33  ############~~~~~~~#################################
34  ####################################################
```

Rows not shown are stone. Gates B 23,25 2x2 shut. Goals W 41,14 9x5 >= 31. Clay 0. Digs 1.

Spots: `bend` = dig at (12,9), `basin` = dig at (19,7).

- **Decision.** 30 cells of spare water: pour them into the basin (30 of 31!) or into the bend of the leaking pipe?
- **Aha.** A column of water is a plug. It holds as much as it is high, and it costs nothing.
- **Solution** (`bend rest B`; on the prototype W 34/31 after 11 s):
  1. Dig the plug over the bend; the bend fills to the brim.
  2. B. The leak now holds 16; the water goes up the other tube.
- **Obvious first try.** Dig the other plug: 30 cells for free, only one is missing: the kettle cannot give even that one: the empty bend lets the steam out, and part of the 30 runs back down the tube: 13 of 31.
- **Other traps.** B first: the bend holds 7, then the steam blows through: 0 of 31. Digging the right plug late, when the kettle has already blown off much of its water: 17 of 31.
- **Par.** 2 moves; clean run: at most 14 cells lost.
- **Teaches.** Water seals; thinking about what a leak needs.
- **Hints.** 1: "WHAT CAN THE BEND HOLD?" 2: "A COLUMN OF WATER IS A PLUG"

#### 13. STONE SEAL

Goal: 23 water in the basin. The player has: 1 lump, valves A and B. Difficulty 6.

```
    0123456789012345678901234567890123456789012345678901
 1  ####################################################
 2  ######################%%%%%%%%%%%%%%################
 3  ######################              ################
 4  ######################LLLLLLLLLLLLLL################
 5  ######################LLLLLLLLLLLLLL################
 6  ######################LLLLLLLLLLLLLL################
 7  ######################LLLLLLLLLLLLLL################
 8  ######################BB##########AA####%###########
 9  ######################BB##########AA#### ###########
10  ########                ##########  #### ###########
11  ########                ##########  #### ####%%%%%##
12  ########    ######################  ####          ##
13  ########    ######################  ####          ##
14  ########    ######################  ######  #     ##
15  ########    ######################  ######  #     ##
16  ########    ######################  ######  #     ##
17  ########    ######################    %###  #     ##
18  ########    ######################    %###  #     ##
19  ########    ######################  ######  ########
20  ########    #                 ####  ######      %###
21  ########    #                 ####  ######      %###
22  ########    #~~~~~~~~~~~~~~#  ####  ######~~########
23  ########    =~~~~~~~~~~~~~~#  ####  ######~~########
24  ########    =~~~~~~~~~~~~~~#~~####~~######~~########
25  ########    =~~~~~~~~~~~~~~#~~~~~~~~######~~########
26  ########    =~~~~~~~~~~~~~~#~~~~~~~~######~~########
27  ########    =~~~~~~~~~~~~~~###############~~########
28  ########    =~~~~~~~~~~~~~~###############~~########
29  ############========#####~~~~~~~~~~~~~~~~~~~########
30  #########################~~~~~~~~~~~~~~~~~~~########
31  ####################################################
```

Rows not shown are stone. Gates B 22,8 2x2 shut; A 34,8 2x2 shut. Goals W 45,14 5x5 >= 23. Clay 4. Digs 0.

Spots: `clayTrap` = clay at (34,22), `claySide` = clay at (45,20), `clayTop` = clay at (40,12).

- **Decision.** Three openings, one lump. One is harmless, one can be closed with something else.
- **Aha.** Lava on water becomes stone, and stone holds any pressure.
- **Solution** (`claySide A B`; on the prototype W 25/23 after 6 s):
  1. Clay into the side pipe (it carries about 9).
  2. A: lava falls onto the water in the bend and seals it with stone.
  3. B: the rest of the lava heats the kettle.
- **Obvious first try.** Clay into the bend, that is where the steam comes out: it carries 16 and bursts, and the side pipe is open: 0 of 23.
- **Other traps.** Only A and B: the side pipe takes all the water: 0 of 23. B first: the steam blows the bend empty; lava without water makes no stone.
- **Par.** 3 moves; clean run: at most 45 cells lost.
- **Teaches.** Lava as a tool; everything from chambers 3, 7 and 12 in one picture.
- **Hints.** 1: "WHAT ELSE CAN CLOSE A HOLE?" 2: "LAVA ON WATER IS STONE"

#### 14. HEAVY FIRST

Goal: 40 turns of the wheel, 10 lava, 12 water. The player has: valves A, B and C, one bottle of steam, no fire. Difficulty 7.

```
    0123456789012345678901234567890123456789012345678901
 3  ####################################################
 4  #######################TTTTTT#######################
 5  #######################TTTTTT#######################
 6  ######################        ######################
 7  ######################        ######################
 8  ######################        ######################
 9  #########################CC#########################
10  #####%%%%%%%%%%%#########CC#########################
11  ####            ####!!!!!!!!!!!!####################
12  #### #          ####!!!!!!!!!!!!####################
13  #### #          ####!!!!!!!!!!!!##############%%%%%#
14  #### #          ####!!!!!!!!!!!!#############      #
15  #### ###############!!!!!!!!!!!!############# #    #
16  #### #            AA!!!!!!!!!!!!BB          # #    #
17  #### #            AA!!!!!!!!!!!!BB          # #    #
18  ####~#~~~~~~~~~~~~################LLLLLLLLLL#L#    #
19  ####~#~~~~~~~~~~~~################LLLLLLLLLL#L#    #
20  ####~#~~~~~~~~~~~~################LLLLLLLLLL#L######
21  ####~#~~~~~~~~~~~~################LLLLLLLLLL#L######
22  ####~#~~~~~~~~~~~~################LLLLLLLLLL#L######
23  ####~#~~~~~~~~~~~~################LLLLLLLLLL#L######
24  ####~#~~~~~~~~~~~~################LLLLLLLLLLLL######
25  ####~~~~~~~~~~~~~~##################################
26  ####################################################
```

Rows not shown are stone. Gates C 25,9 2x2 shut; A 18,16 2x2 shut; B 32,16 2x2 shut. Goals T 23,4 6x2 >= 40 from pressure 20; W 6,12 10x3 >= 12; L 47,15 4x5 >= 10. Clay 0. Bottle: every ! holds 320 units of steam (pressure 40). Digs 0.

- **Decision.** One bottle, three jobs. In which order?
- **Aha.** Steam gets weaker with every job. Lava is twice as heavy as water, so its short way up needs more than the long way of the water. Highest pressure first.
- **Solution** (`C g0 B g2 A`; on the prototype T 55/40, W 30/12, L 16/10 after 4 s):
  1. C: the wheel needs 20. It takes the pressure from 40 down to 20.
  2. B when the wheel stops: the lava has to go up 7, that needs 14.
  3. A: 10 are left, enough for the water.
- **Obvious first try.** Water first, it has the longest way: the pressure drops to 10; the wheel never turns.
- **Other traps.** Lava first: wheel 13 of 40. Wheel, then water: lava 6 of 10. All at once: wheel 0.
- **Par.** 3 moves; clean run: at most 2 cells lost.
- **Teaches.** Lava counts double; pressure as a budget. One order of six works.
- **Hints.** 1: "HOW MUCH DOES EACH JOB NEED?" 2: "LAVA IS TWICE AS HEAVY"

#### 15. WHAT GOES UP

Goal: 18 water in the high tank. The player has: valves A and B. Difficulty 5.

```
    0123456789012345678901234567890123456789012345678901
 6  ####################################################
 7  ###############################%%%%%%%%#############
 8  ###############################        #############
 9  ###############################        #############
10  ###############################        #############
11  ###############################        #############
12  ###############################        #############
13  ###############################        #############
14  ##################################  ################
15  ##################################  ################
16  ########%%#########~~~############  ################
17  ########LL#########~~~############  ################
18  ########BB#########~~~############  ################
19  ########BB##########=#############  ################
20  ########  ####              ######  ################
21  ########  ####~~~~~~~~~~~~~~######~~################
22  ########  ####~~~~~~~~~~~~~~######~~################
23  ########  ####~~~~~~~~~~~~~~######~~################
24  ######%%  ####~~~~~~~~~~~~~~######~~################
25  ########  ####~~~~~~~~~~~~~~######~~################
26  ########  ####~~~~~~~~~~~~~~~~~~~~~~################
27  ########  ####~~~~~~~~~~~~~~~~~~~~~~################
28  ########  ####=============#########################
29  ########  OOOOOOOOOOOOOOOOO#########################
30  ####################################################
```

Rows not shown are stone. Gates B 8,18 2x2 shut; A 34,16 2x2 open. Goals W 31,8 8x6 >= 18. Clay 0. Digs 0.

- **Decision.** When to shut the door?
- **Aha.** What the steam pushed up comes down again when it cools. Catch it at the top.
- **Solution** (`B g0 A`; on the prototype W 20/18 after 6 s):
  1. B: the pan of oil burns through once.
  2. Watch the gauge; when the tank is full and the gauge stands still, shut A.
- **Obvious first try.** B and wait for the win: the fire dies, the cold plate drinks the steam, all water runs back: 0 of 18.
- **Other traps.** Shut A first: nothing can rise. Shutting it too early keeps too little. The window is about a second and a half.
- **Par.** 2 moves; clean run: at most 2 cells lost.
- **Teaches.** Cold plates; steam shrinks. The only chamber where the moment itself is the task.
- **Hints.** 1: "WHAT HAPPENS WHEN THE FIRE IS OUT?" 2: "COLD STEAM TAKES NO ROOM"

#### 16. THE STILL

Goal: 26 water in the far basin. The player has: half a lump, valves A, B and C. Difficulty 6.

```
    0123456789012345678901234567890123456789012345678901
 0  ####################################################
 1  ##################%%%%%%%%%%%%%#####################
 2  ##################             #####################
 3  ###%%%%###########~~~~~~~~~~~~~#####################
 4  ###    ###########~~~~~~~~~~~~~#####################
 5  ###LLLL###########~~~~~~~~~~~~~AA                 ##
 6  ###LLLL###########~~~~~~~~~~~~~AA                 ##
 7  ###LLLL###########~~~~~~~~~~~~~##                 ##
 8  ###LLLL###########~~~~~~~~~~~~~########%%#######  ##
 9  ###LLLL#######  CC~~~~~~~~~~~~~#################  ##
10  ###BBBB#######  CC~~~~~~~~~~~~~##                 ##
11  ###BBBB#######  #################                 ##
12  ###    #######  #################                 ##
13  ###    #######  #################=============##  ##
14  ###    #                                      ##  ##
15  ###    #                                      ##  ##
16  ###    #                                      ##  ##
17  ###    #          ##%%%%%%%%%%%%####          ######
18  ###    #          ##################          ######
19  ###    =          ##################          ######
20  ###    =          ##################          ######
21  ###    =          ##################          ######
22  ###    =          ##################          ######
23  ###    =          ##################################
24  ###    =          ##################################
25  #######==========###################################
26  ####################################################
```

Rows not shown are stone. Gates B 3,10 4x2 shut; A 31,5 2x2 shut; C 16,9 2x2 shut. Goals W 36,17 10x6 >= 26. Clay 2. Digs 0.

Spots: `road` = clay at (39,7), `gallery` = clay at (25,16).

- **Decision.** One tank, two outlets at different heights, and one hole to close: the one on the water road or the wide one in the gallery?
- **Aha.** Steam crosses a hole that water cannot. It turns back into water where it is cold.
- **Solution** (`road A 40 C 60 B`; on the prototype W 36/26 after 12 s):
  1. Clay over the small grate on the upper road.
  2. A (high outlet): cold water runs over the copper roof of the basin.
  3. C (low outlet): the rest fills the pot.
  4. B: the pot boils, the steam drifts over the open grate and drips off the cold roof.
- **Obvious first try.** C first: the pot needs water: the tank sinks below the outlet of A; the roof stays warm and the steam leaves through the grate: 0 of 26.
- **Other traps.** Clay on the gallery grate, a bridge: two cells of twelve; and the upper road loses its water. No clay: the cold water never arrives.
- **Par.** 4 moves; clean run: at most 14 cells lost.
- **Teaches.** High outlet first; cooling as a way to move water.
- **Hints.** 1: "WHERE DOES STEAM TURN TO WATER?" 2: "THE TANK SINKS. WHO RUNS DRY FIRST?"

#### 17. THE LONG STRAW

Goal: 40 water in the high basin; the well lies 5 to 9 cells below. The player has: valves A (vent), B (fire), C (cold). Difficulty 7.

```
    0123456789012345678901234567890123456789012345678901
 0  ####################################################
 1  ######%%%%%%%%%%%%##################################
 2  ######            #######################%%%%#######
 3  ######            #######################    #######
 4  ######~~~~~~~~~~~~########%%%%#####%%####LLLL#######
 5  ######~~~~~~~~~~~~CC            ###  ####LLLL#######
 6  ######~~~~~~~~~~~~CC            ###  ####LLLL#######
 7  ####################            ###  ####LLLL#######
 8  ####################============###  ####BBBB#######
 9  ####################                    #BBBB#######
10  ####################                    #    #######
11  #%%%%%%%%%%%%%%#####                    #    #######
12  #              #                ##      #    #######
13  #              #                ##      #    #######
14  #              #  ##            ##~~~~~~=    #######
15  #              #  ##            ##~~~~~~=    #######
16  #              #  ##            ##~~~~~~=    #######
17  #~~~~~~~~~~~~~~#~~##            ##~~~~~~=    #######
18  #~~~~~~~~~~~~~~#~~##            ##=======###########
19  #~~~~~~~~~~~~~~#~~##################################
20  #~~~~~~~~~~~~~~#~~##################################
21  #~~~~~~~~~~~~~~#~~##################################
22  #~~~~~~~~~~~~~~#~~##################################
23  #~~~~~~~~~~~~~~#~~##################################
24  #~~~~~~~~~~~~~~#~~##################################
25  #~~~~~~~~~~~~~~#~~##################################
26  #~~~~~~~~~~~~~~#~~##################################
27  #~~~~~~~~~~~~~~#~~##################################
28  #~~~~~~~~~~~~~~~~~##################################
29  #~~~~~~~~~~~~~~~~~##################################
30  ####################################################
```

Rows not shown are stone. Gates B 41,8 4x2 shut; A 35,6 2x2 open; C 18,5 2x2 shut. Goals W 20,12 12x7 >= 40. Clay 0. Digs 0.

- **Decision.** There is nothing to push the well water with. What can pull it?
- **Aha.** Boil with the vent open: the steam drives the air out. Shut it, cool it: the empty space sucks.
- **Solution** (`B 230 A C`; on the prototype W 80/40 after 11 s):
  1. B with the vent open, until the pot is dry and the room is white.
  2. Shut A.
  3. C: the cold roof drinks the steam, the pressure falls to -10 and the well comes up.
- **Obvious first try.** Shut the vent first, as in every chamber before: the air stays in; after cooling only the old pressure is left: 23 of 40 (that is just condensed steam).
- **Other traps.** Cool with the vent open: air comes in instead of water: 21 of 40.
- **Par.** 3 moves; clean run: at most 2 cells lost.
- **Teaches.** Vacuum. It turns the habit of act 2 (shut the vent first) upside down.
- **Hints.** 1: "WHAT ELSE IS IN THE ROOM BUT STEAM?" 2: "STEAM CAN VANISH. AIR CANNOT."

#### 18. PULL, THEN PUSH

Goal: 14 water in the high basin, 15 cells above the well. The player has: valves A (lever), B (fire), C (cold). Difficulty 7.

```
    0123456789012345678901234567890123456789012345678901
 6  ####################################################
 7  ###########%%%%#####################################
 8  #%%%%%%####    #################%%%%%%%%%%##########
 9  #        ##LLLL#################          ##########
10  #        ##LLLL#################~~~~~~~~~~##########
11  #      # ##LLLL#################~~~~~~~~~~##########
12  #      # ##LLLL#####%%%%########~~~~~~~~~~##########
13  #      # ##BBBB#              CC~~~~~~~~~~##########
14  #      # ##BBBB#              CC~~~~~~~~~~##########
15  #      # ##    #A#============######################
16  #      # ##    #%#ssssssssssss######################
17  ######## ##    ###ssssssssssss######################
18  ######## ##    ###ssssssssssss######################
19  ######## ##    ===ssssssssssss#######%%%%%%%%%%%%%%#
20  ########A##    ===ssssssssssss#######              #
21  ########A##    ===ssssssssssss#######              #
22  ######## ##    ===ssssssssssss    ss#              #
23  ########~##    ===ssssssssssss    ss#              #
24  ########~######=========####~~####~~#~~~~~~~~~~~~~~#
25  ########~###################~~####~~#~~~~~~~~~~~~~~#
26  ########~~~~~~~~~~~~~~~~~~~~~~####~~#~~~~~~~~~~~~~~#
27  ########~~~~~~~~~~~~~~~~~~~~~~####~~#~~~~~~~~~~~~~~#
28  ##################################~~#~~~~~~~~~~~~~~#
29  ##################################~~#~~~~~~~~~~~~~~#
30  ##################################~~#~~~~~~~~~~~~~~#
31  ##################################~~#~~~~~~~~~~~~~~#
32  ##################################~~~~~~~~~~~~~~~~~#
33  ##################################~~~~~~~~~~~~~~~~~#
34  ####################################################
```

Rows not shown are stone. Gates A 16,15 1x1 shut; C 30,13 2x2 shut; B 11,13 4x2 shut; A 8,20 1x2 shut; A 32,22 2x2 open. Goals W 1,11 6x6 >= 14. Clay 0. Digs 0.

- **Decision.** Suction lifts 10 at most, the basin is higher. How do you split the way?
- **Aha.** Pull, switch over, push: one of the first steam pumps worked like this.
- **Solution** (`C rest A B`; on the prototype W 18/14 after 12 s):
  1. C: the cylinder full of steam cools and fills itself from the well.
  2. A: one lever shuts the foot valve, opens the riser and drains the cold plate.
  3. B: fire. The steam pushes the water up.
- **Obvious first try.** B at once: the steam goes down the foot pipe into the well.
- **Other traps.** C, then B without the lever: it pushes the water back down where it came from. Lever first: the riser is open, the cooling only draws air: 0 of 14.
- **Par.** 3 moves; clean run: at most 45 cells lost.
- **Teaches.** A machine with two strokes; linked gates.
- **Hints.** 1: "HOW FAR UP CAN YOU SUCK WATER?" 2: "COLD STEAM PULLS, HOT STEAM PUSHES"

#### 19. ONE FIRE

Goal: 22 water in the basin. The player has: valves A (door), B, C. Difficulty 8.

```
    0123456789012345678901234567890123456789012345678901
 0  ####################################################
 1  ####%%%%############################################
 2  ####    ############################################
 3  ####LLLL############################################
 4  ####LLLL############################################
 5  ####LLLL############################################
 6  ####LLLL#####################%%#####################
 7  ####BBBB##################     #####################
 8  ####BBBB################## ##  #####################
 9  ####    ################## ##  #####################
10  ####    #              ### ##  #####################
11  ####    #~~~~~~~~~~~~~~###~##  #####################
12  ####    #~~~~~~~~~~~~~~###~##  #####################
13  ####    #~~~~~~~~~~~~~~###~##  ######%%%%%%%%%%#####
14  ####    #~~~~~~~~~~~~~~###~##  ###             #####
15  ####    =~~~~~~~~~~~~~~###~##  ### ##          #####
16  ####    =~~~~~~~~~~~~~~###~##  ### ##          #####
17  ####    =~~~~~~~~~~~~~~###~##  ### ##          #####
18  ####    =~~~~~~~~~~~~~~###~##  ### ##          #####
19  ####    =~~~~~~~~~~~~~~###~##  ### ##          #####
20  ####CCCC=======######~~~~~~##  ### #################
21  ####CCCC#############~~~~~~##  ### #################
22  ####    #####################  ### #################
23  ####    #########              ### #################
24  ####    #########              ### #################
25  ####    #########  ############### #################
26  ####    #########  ############### #################
27  ####    #            ############# #################
28  ####    #            ############# #################
29  ####    #            ############# #################
30  ####    =            ############# #################
31  ####    =            ############# #################
32  ####    =            ############# #################
33  ####    =            ############# #################
34  ####    =            ############# #################
35  ########=======####~~~~~~~~~~~~~~~~#################
36  ###################~~~~~~~~~~~~~~~~#################
37  ####################################################
```

Rows not shown are stone. Gates B 4,7 4x2 shut; C 4,20 4x2 shut; A 22,23 2x2 open. Goals W 37,15 10x5 >= 22. Clay 0. Digs 0.

- **Decision.** One helping of lava, two kettles. When may it fall to the second one?
- **Aha.** The fire can work twice, if the water gets there before it.
- **Solution** (`B 220 A C`; on the prototype W 25/22 after 16 s):
  1. B: the lava heats the upper kettle, the water goes over the top into the lower one.
  2. When the upper kettle is empty: shut the door A.
  3. C: the same lava falls to the lower kettle.
- **Obvious first try.** C early, so that both boil: the upper kettle has not delivered yet and never will: 0 of 22.
- **Other traps.** C without the door: the steam leaves through the inlet, 0 of 22. Door shut from the start: the water piles up outside. Shutting the door too early leaves the lower kettle half empty.
- **Par.** 3 moves; clean run: at most 2 cells lost.
- **Teaches.** Using a resource twice; planning two moves ahead.
- **Hints.** 1: "THE LAVA CAN ONLY BE IN ONE PLACE" 2: "A DRY KETTLE MAKES NO STEAM"

#### 20. COLD FORGE

Goal: 26 water in the basin. The player has: 3 lumps, valve A. Difficulty 8.

```
    0123456789012345678901234567890123456789012345678901
 1  ####################################################
 2  ####################################%%%%%%%%%%%%%%##
 3  ####################################~~~~~~~~~~~~~~##
 4  ####################################~~~~~~~~~~~~~~##
 5  ####################################~~~~~~~~~~~~~~##
 6  ####################################~~~~~~~~~~~~~~##
 7  ####################################~~~~~~~~~~~~~~##
 8  ####################################~~~~~~~~~~~~~~##
 9  ####################################~~~~~~~~~~~~~~##
10  ####################################~~~~~~~~~~~~~~##
11  ####################%%#########################AA###
12  ####################  #########################AA###
13  ##%%%%%%%%##########  #########################  ###
14  ##             #####  #########################  ###
15  ##             #####  #########################  ###
16  ##        ###  #####  #########################  ###
17  ##        ###  #####  #########################  ###
18  ##        ###  #         ######################  ###
19  ##        ###~~#~~~~~~~~~######################  ###
20  ##        ###~~#~~~~~~~~~##############%%######  ###
21  ###########%#~~#~~~~~~~~~##############  ######  ###
22  ########### #~~#~~~~~~~~~##############  ######  ###
23  ########### #~~#~~~~~~~~~##############  ######  ###
24  ########### #~~~~~~~~~~~~##############  ######  ###
25  ########### #~~~~~~~~~~~~##############  ######  ###
26  ########### ###==========##############  ######  ###
27  ###########               #############  ######  ###
28  ######################### #######                 ##
29  ######################### #######                 ##
30  ######################### #        ##             ##
31  ######################### #        ##             ##
32  #########################L#LLLLLLLL##             ##
33  #########################L#LLLLLLLL##             ##
34  #########################L#LLLLLLLL##             ##
35  #########################LLLLLLLLLL##             ##
36  #####################################             ##
37  ####################################################
```

Rows not shown are stone. Gates A 47,11 2x2 shut. Goals W 2,16 8x5 >= 26. Clay 12. Digs 0.

Spots: `cellar1` = clay at (39,25), `cellar2` = clay at (39,23), `boiler1` = clay at (20,15), `boiler2` = clay at (20,13).

- **Decision.** Two vents, three lumps, and one valve that starts everything. Which vent carries more?
- **Aha.** Falling water squeezes air, the air lifts the lava under the kettle, the lava makes the steam. The cold side carries more, because lava is heavy.
- **Solution** (`cellar1 cellar2 boiler1 A`; on the prototype W 40/26 after 6 s):
  1. Two lumps in the cellar vent.
  2. One lump in the kettle vent.
  3. A, and hands off.
- **Obvious first try.** Two lumps on the kettle, it has the fire: the cellar vent bursts just above 10; only a little lava reaches the pan: 2 of 26.
- **Other traps.** One lump each, one kept in hand: the same burst: 2 of 26. A at once: the air leaves, the lava stays where it is: 0 of 26.
- **Par.** 4 moves; clean run: at most 2 cells lost.
- **Teaches.** Everything about pressure in one chain reaction the player prepares and then watches.
- **Hints.** 1: "WHAT MUST THE AIR LIFT?" 2: "LAVA IS TWICE AS HEAVY AS WATER"

#### 21. LONG FUSE (breather)

Goal: 24 turns, 10 water, and 45 oil left in the store. The player has: 1 lump, valve B. Difficulty 3.

```
    0123456789012345678901234567890123456789012345678901
10  ####################################################
11  ###################################%%%%%%%%#########
12  ##############################             #########
13  ##############################             #########
14  ##############################  ###        #########
15  ##############################  ###        #########
16  ##%%%#####TTTTTT##############  ###        #########
17  ##   #####TTTTTT##############  ###        #########
18  ##L  ###          ####       #  ###        #########
19  ##BBB###          ####~~~~~~~#~~####################
20  ##BBB###~~~~~~~~~~####~~~~~~~#~~####################
21  ##   ###~~~~~~~~~~####~~~~~~~#~~####################
22  ##   ###~~~~~~~~~~####~~~~~~~#~~####################
23  ##   ###~~~~~~~~~~####~~~~~~~#~~####################
24  ##   ###~~~~~~~~~~####~~~~~~~~~~################%%##
25  ##   ###==========####========##########          ##
26  ##   OOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOOO##
27  ##OOOO##################################OOOOOOOOOO##
28  ########################################OOOOOOOOOO##
29  ########################################OOOOOOOOOO##
30  ########################################OOOOOOOOOO##
31  ########################################OOOOOOOOOO##
32  ####################################################
```

Rows not shown are stone. Gates B 2,19 3x2 shut. Goals T 10,16 6x2 >= 24 from pressure 6; W 35,14 8x5 >= 10; O 40,26 10x6 >= 45. Clay 4. Digs 0.

Spots: `cut` = clay at (35,25), `early` = clay at (19,25).

- **Decision.** Where do you cut the fuse?
- **Aha.** Fire runs along oil. You may even cut it while it burns.
- **Solution** (`cut B`; on the prototype T 101/24, W 13/10, O 60/45 after 6 s):
  1. Clay into the fuse behind the second kettle.
  2. B, and enjoy it.
- **Obvious first try.** Light it and see: both kettles do their work, then the store burns: oil 0 of 45.
- **Other traps.** Cut it right after the first kettle: the second one stays cold.
- **Par.** 2 moves; clean run: at most 5 cells lost.
- **Teaches.** A breather before the last one.
- **Hints.** 1: "WHERE DOES THE FUSE END?" 2: "CLAY STOPS FIRE TOO"

#### 22. THE GREAT ENGINE

Goal: 11 water in the high basin and 16 turns of the wheel. The player has: 1 lump, free digging, valves A, B and C. Difficulty 9.

```
    0123456789012345678901234567890123456789012345678901
 4  ####################################################
 5  ################################%%%%%%%%%%%%%%######
 6  ################################              ######
 7  ###########%%%%#################              ######
 8  #%%%%%%####    #############  ##~~~~~~~~~~~~~~######
 9  #        ##LLLL#############  CC~~~~~~~~~~~~~~######
10  #        ##LLLL#############  CC~~~~~~~~~~~~~~######
11  #      # ##LLLL#############  ######################
12  #      # ##LLLL#####%%%%####  ######################
13  #      # ##BBBB#              ####          TT######
14  #      # ##BBBB#              ####          TT######
15  #      # ##    #A#============####          TT######
16  #      # ##    #%#sssssssssssscc            TT######
17  ######## ##    ###sssssssssssscc            TT######
18  ######## ##    ###ssssssssssss######################
19  ######## ##    ===ssssssssssss#######%%%%%%%%%%%%%%#
20  ########A##    ===ssssssssssss#######              #
21  ########A##    ===ssssssssssss#######              #
22  ######## ##    ===ssssssssssss    ss#              #
23  ########~##    ===ssssssssssss    ss#              #
24  ########~######=========####~~####~~#~~~~~~~~~~~~~~#
25  ########~###################~~####~~#~~~~~~~~~~~~~~#
26  ########~~~~~~~~~~~~~~~~~~~~~~####~~#~~~~~~~~~~~~~~#
27  ########~~~~~~~~~~~~~~~~~~~~~~####~~#~~~~~~~~~~~~~~#
28  ##################################~~#~~~~~~~~~~~~~~#
29  ##################################~~#~~~~~~~~~~~~~~#
30  ##################################~~#~~~~~~~~~~~~~~#
31  ##################################~~#~~~~~~~~~~~~~~#
32  ##################################~~~~~~~~~~~~~~~~~#
33  ##################################~~~~~~~~~~~~~~~~~#
34  ####################################################
```

Rows not shown are stone. Gates A 16,15 1x1 shut; C 30,9 2x2 shut; B 11,13 4x2 shut; A 8,20 1x2 shut; A 32,22 2x2 open. Goals T 44,13 2x5 >= 16 from pressure 8; W 1,11 6x6 >= 11. Clay 4. Digs free.

Spots: `neck` = clay at (32,16), `dig1` = dig at (31,17), `dig2` = dig at (33,17).

- **Decision.** Five moves, two strokes, two goals at different pressures, and an old plug that is too thin.
- **Aha.** Everything the player knows: thicken the plug, pull, switch, push, and only then let the wheel have the rest.
- **Solution** (`neck C rest A B g1 dig1`; on the prototype T 65/16, W 11/11 after 12 s):
  1. One lump behind the old clay in the neck (10 becomes 20).
  2. C: pull.
  3. A: switch over.
  4. B: push, wait until the basin is full.
  5. Dig into the plug: the thin rest bursts by itself and the wheel runs on what is left.
- **Obvious first try.** Leave the old plug as it is: it bursts at 10 in the second stroke; the wheel takes everything, basin 0.
- **Other traps.** Open the wheel as soon as there is pressure: it caps the engine at 8: basin 0. Fire first, or lever first: the cylinder is empty, there is nothing to push.
- **Par.** 5 moves; clean run: at most 46 cells lost.
- **Teaches.** The end.
- **Hints.** 1: "WHEN IS THE OLD CLAY TOO THIN?" 2: "THE WHEEL TAKES ALL ABOVE 8"

## 5. What the player sees and hears

**Gauges.** Every closed space of 12 cells or more whose pressure is not 0 shows a number in a small brass frame near its
ceiling: "8", "-4". Colour of the number: blue below 0, white to 10, amber to 20, red above. The HUD repeats the number of the
space under the cursor, so nothing depends on reading small digits: `P 12`. On clay the HUD says `HOLDS 10  BEARS 8`, on a
valve its letter and state, on a wheel `FROM 8`.

**The lift line.** In every open pipe that hangs on a pressed body of liquid, a dotted line shows how high the present pressure
would lift it. It climbs while the kettle heats. This is the most important drawing of the game: the player sees that the
line will stop below the lip, or that it will reach the side pipe first.

**Steam.** Density of the puffs = share of steam in the space, speed and brightness = pressure. At rest: few slow grey puffs.
From 10 on: dense, quick, a shimmer at the walls. Suction: short blue strokes that run towards the cold plate. Pure steam in
an open room is an even white, so that "the air is out" can be seen (chamber 17).

**Plugs.** From 70% of their strength clay and brick shake by one pixel and dust falls, with a rattle that speeds up. At the
burst: a flash of 3 frames, chunks along the flow, a short shake of the picture, a deep thump.

**Copper** glows orange when hot, is frosted blue when cold, plain when neither. Lava, burning oil and hot copper are the only
glowing colours; everything that can be opened carries the colour of its valve letter, and open gates keep a frame in that
colour, so that a gate that starts open is visible (chambers 4, 15, 17, 18, 19 and 22).

**Sound.** The boiler hums and its pitch follows the highest gauge. A vent that lets steam out whistles. Suction gurgles. The
wheel ticks at its speed. Lava on water hisses. A lever clunks.

**When it goes wrong.** Measured on 60 failing plays: "there is not enough water left" is almost never true, and waiting until
nothing moves can take 25 seconds. So the game does not wait for the end, it names the trouble where it happens, with a small
sign at the place and one word: `BURST`, `STEAM LOST` (a kettle boils into an open space for half a second), `SPILLED` (3 cells
went into a grate), `BOILED DRY`. The first sign, or the moment when everything stands still, comes 1.5 seconds after the last
move in the median and within 11 seconds in 9 of 10 plays. One play shows no sign at all: in chamber 18 without the lever,
cold plate and fire hold each other in balance. When nothing moves for 2 seconds and the goals are not met, the
SELECT key blinks. The signs are facts, not verdicts: some solutions also spill or let steam out on purpose (chambers 12, 16, 17).

**Hints.** The banner shows only the name and the goal. START, HINT gives the first line, a second press the second one. After three
failed attempts at a chamber the word HINT blinks once. Hint 1 is a question, hint 2 is the principle; neither names a spot
or a valve order. Each fits one line of 38 letters.

## 6. Take back and restart

SELECT, short: the last action is taken back; the chamber stands exactly as before it (grid, air, steam, counters, goals).
The last 8 actions are kept. SELECT, held for half a second: the chamber starts again at once, without a fade. Neither
costs stars for solving, only the third star asks for a run without take back. An action that did nothing (digging air) is
not stored. Memory: one state is 2,184 cells plus two gas values each, about 11 KB with 16-bit gas, 90 KB for 8.

## 7. Stars, marks and the global scoreboard

- **1 star:** solved.
- **2 stars:** solved within the par number of moves (a valve press, a dig that removes something and a lump of clay are one
  move each).
- **3 stars:** within par, clean (at most the number of lost cells given for the chamber) and without take back. "Clean" is what
  separates understanding first from repairing later: lighting the fire and then closing the leak loses water.
- **Chamber mark** (for the scoreboard): 1000 - 50 for each move over par - 5 for each lost cell over the clean limit - 3 for
  each second over the par time, never below 100 for a solved chamber. The clock starts with the first action, so thinking
  is free. The par time is the running time of the solution in the list plus 25%.
- **Board `main`:** the sum of the best mark of each chamber, at most 22,000. It cannot be farmed: replaying only helps when the
  solution is better. It is sent when a chamber's best mark rises, and only then. The tag uses slots 58..63 like every cart.

## 8. Saves

64 slots exist. New layout: 0 magic (new value), 1 highest open chamber, 2..23 stars, 24..45 best marks, 46 stars of the old
game, 47 flags (hint seen, note seen), 48..57 free, 58..63 scoreboard tag.

When the old magic value is found: the old star slots 2..31 are added up into slot 46, the new stars start at 0, and players who
had opened old chamber 11 or more start with acts 1 and 2 open, with 21 or more also act 3. One note is shown once: "THE WORKS
WERE REBUILT. 22 NEW CHAMBERS. YOUR n OLD STARS ARE KEPT ON THE TITLE." The title shows them as a small old brass plate. Nothing
is thrown away without a word.

**Opening chambers.** Two unsolved chambers are always open, so one hard chamber never stops the game. The lab stays open from
the start and gets the new cells (copper, grate, brick) as brushes.

## 9. Tests and definition of done

1. **Same simulation.** The cart replays every golden file of the reference (82 plays: all solutions and all obvious tries) with
   the same hash of the grid every 30 steps.
2. **Solutions with human hands.** Each solution with random delays (6 to 50 steps between moves, 5 to 30 after waiting): 40 of
   40 must win. True on the prototype for all 22.
3. **Obvious tries lose.** All 60 of them, as listed.
4. **Order control.** The explorer plays every order of every valve, dig and clay spot. For each chamber the set of winning
   orders is written down; a change of a map that makes a new order win must be looked at by a person. This is the test that the
   old sweep did not have. With one move less than par nothing may win (true for all 22; this check already found and closed
   two shortcuts).
5. **At rest.** No chamber moves before the first action.
6. **A person plays all 22 before the cart is merged**, without this document, and says for each: what did you try first, why
   did it fail, did you know why. A chamber where the answer is "I just tried things" goes back.
7. Take back restores the same hash; old saves convert; the board is sent only when a best mark rises.
8. Units per tick and time on the handheld (section 10).

Numbers may be tuned, but after any change of a constant or a map run 1 to 5 again: some margins are narrow on purpose.
Chamber 15 loses its point if the tank stays full for 2 seconds by itself (it is 51 steps of the 60 needed now).

## 10. Performance

- The step is split over two ticks; a settled chamber costs nothing.
- Label row runs with a union-find instead of a flood fill, numbered by their first cell so that the numbers match the
  reference. Lists of copper and plugs change only with the terrain.
- Terrain spans: rebuild only the rows that changed. The full rebuild after a dig is about 350,000 of today's 712,000 units.
- Goal: worst tick under 500,000 units, average under 150,000, measured on the handheld and in the browser while the solutions
  and the obvious tries play.

## 11. Order of work

1. Simulation, golden files, take back. 2. Maps and goals, the order control. 3. Gauges, lift line, signs, plugs, sounds.
4. Stars, marks, saves, scoreboard, hints. 5. A person plays. 6. Tuning, web modules, docs.

## 12. What is least certain

- **Fun was not measured.** The prototype proves that decisions exist, that obvious tries fail and that solutions are robust. No
  person has played the chambers yet. The difficulty numbers are the designer's guess.
- **The lift line and the gauges carry the game.** Without them chambers 3, 7, 9 and 14 are guesswork. If they do not read well
  on a 3 inch screen, solve that before anything else.
- **Chambers with one choice out of two or three** (2, 5, 6, 10, 12) can be solved by trying. They are short and sit early;
  only the third star and the mark reward knowing.
- **Chamber 15** asks for a moment, which goes against the rest of the game. If players dislike it, a slower cold plate and a
  higher target make it easier.
- **Balance hangs on constants.** The maps were tuned with these numbers; a faster boiler changes several chambers at once.

## Changes after the blind play-through (2026-12-23)

The maps in the chamber sections above are the first drafts; the shipped chambers are `console/tests/steamworks_ref/lv*.js`. Changed since:
- HEAVY FIRST is called WHEEL FIRST (the wheel goes first).
- SKIM THE OIL has a spout valve A, a brick lid in the tank roof and a pressure goal: dig the middle plug, B, wait for the oil meter, shut A so the tank holds pressure 14.
- WATER LOCK starts with a dry bend and its leak ends in a standpipe, so nothing is spilled on the winning line.
- STONE SEAL has one small tank of lava; the fire needs its lava first: claySide, B, A.
- PULL, THEN PUSH starts at rest: no copper that touches gas is cold at the start.
- ONE BANG is unchanged and still open: any wait wins (see TODO.md, Steamworks Overhaul).


## Changes after the finish round (2026-12-23, second)

Decided by the main session: a chamber that is no real decision does not ship. The game has 19 chambers now.
- **Out of the game:** ONE BANG (the sill doses the oil, so any wait wins) and WATER LOCK (a one-in-two guess with free order). Their level
  sources are `console/tests/steamworks_ref/parked.js` (parked, not loaded); the analysis is in TODO.md.
- **Numbers the player sees** (the numbers of the chamber sections above are design numbers, not these): 1 FIRST CUT, 2 STUCK TANK, 3 LEVEL BEST,
  4 COLD PRESSURE, 5 EASY WAY OUT, 6 THIN CLAY, 7 TOP UP FIRST, 8 WHISTLE STOP, 9 SKIM THE OIL, 10 STONE SEAL, 11 WHEEL FIRST, 12 WHAT GOES UP,
  13 THE STILL, 14 THE LONG STRAW, 15 PULL, THEN PUSH, 16 ONE FIRE, 17 COLD FORGE, 18 LONG FUSE, 19 THE GREAT ENGINE.
- **Stars and board:** at most 3 x 19 = 57 stars; the board `main` is the sum of the best marks, at most 19,000. The level select has two pages
  (10 and 9 chambers).
- **Saves:** slots keep their meaning (2.. stars, 24.. marks, 46 old stars); the magic is new. A save of the unreleased 21-chamber build is
  converted chamber by chamber (the stars and marks of the two parked chambers are dropped); a save of the released 30-chamber game keeps its
  stars as OLD STARS and opens act 2 (chamber 7) or act 3 (chamber 11).
- **SKIM THE OIL:** the tank has a three-row gas space under its roof; the three windows sit in the gas (the steam leaks out), deep in the oil
  (the winning one) and in the water (a closed pocket behind it). The layers tell them apart.
- **PULL, THEN PUSH:** one copper cell cools the vessel, so the suction needs about 4 s; C, A, B pressed quickly loses; the player waits for the
  gauge to fall. C, B, A at half a second between presses still wins (2 of 6 orders).
- **Order of the first chambers:** checked with the dull-player tool and kept (two breathers, then LEVEL BEST and COLD PRESSURE).


## Primer and honest cuts (2026-12-24)

- **Cuts:** in a room with a limited number of cuts one press of A is one cut. The cut takes the position within one cell of the frame that takes the most dirt (nearest wins a tie; a frame that touches nothing cuts nothing and says so). The frame marks exactly the cells that will go. The head line shows the cuts left as pick marks beside A. Rooms with unlimited cuts keep the held A.
- **Rooms 1 and 2:** the plugs are two cells high, so every touching cut takes the whole plug (before: 376 of 1600 pairs of cursor positions won in room 1, 36 of 1521 in room 2; after: every pair that cuts the two right plugs wins, 512 of 1024 and 512 of 2304; no partial cut is left).
- **Pieces:** nine short practice rooms on the real simulation, in `console/tests/steamworks_ref/primer.js` (generated to `primer_gen.ember`): CUT (before room 1), AIR (2), VALVE (3), CLAY (3), PUSH (4), STEAM (5), BURST (6), WHEEL (8), COLD (12). Each has one line, a button picture, cannot be lost (it restarts itself when stuck), is skippable and comes once (bits in slot 47). A piece comes before the room that needs it; for old saves only for unsolved rooms. HOW IT WORKS in the title menu plays any of them again.
- **Not built:** LAVA and OIL pieces (see TODO.md).
- **Reason line:** when nothing has moved for 2 s (or the goals have not grown for 10 s) the bottom shows the reason, never the solution, and how to go back.
- **HUD:** rooms with valves show "A:VALVE".

## Steamworks: a piece before every new rule (2026-12-24, second round)

- [x] 19 practice pieces (HOW IT WORKS, scrolling list, all named in order): CUT, AIR, VALVE, CLAY, PUSH, STEAM, BURST, DRY KETTLE (before 7), WHEEL and CUT CLAY (before 8), OIL and HOLD (before 9), STONE (10), LAVA (11), COLD and OIL FIRE (12), STILL (13), SUCTION (14), FUSE (18). At most two in a row before a room. Each ends with a second of quiet and its rule (at most 32 letters) in a box that stays until A.
- [x] Ten one-time labels point at a sign the first time it shows in a room (minus gauge, trembling plug, hold ring, P and SPACE line, S, O, G, L, valve letter, lift line); slot 47 bits 20..29. Pieces keep bits 0..18, bit 30 = all skipped.
- [x] Reason line: oil lost or burned up ("THE OIL LEAKED AWAY", "THE OIL BURNED UP").
- [x] Room 9: the frame over a plug cuts that plug, between two plugs it cuts nothing and says so (tested).
- [ ] Watch with a blind player: whether the pieces are too many for a player who knows the game (skip is on START), and whether the boxes cover scene parts.

- [x] Labels wait for their piece (round 2 fix): the pressure line and the lift line come in PUSH, the trembling plug in BURST, goal letters in the piece that first shows them; in a chamber a label shows if its piece is done or skipped, or the room is the one that needs it (old saves). Order in a fresh game: AIR minus gauge, PUSH lift line and pressure line, STEAM valve letter, BURST G and trembling, WHEEL S, OIL O, HOLD ring, LAVA L.

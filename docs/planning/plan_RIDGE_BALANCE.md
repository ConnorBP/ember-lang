# plan_RIDGE_BALANCE: Ridge Run's gyro, MAGWHEELS, prices and hard-stage pay

**Status:** design, 2026-12-22, branch `feat/ridge-run-balance`. The numbers were tried in a simulator. The cart is not changed yet.

**The request** (user, 2026-12-22): "When the engine and gyro are upgraded a lot it becomes VERY easy to do a backflip any time you go down
the slightest incline. We need to add more wind up time to the gyro effect and we should have an extra expensive upgrade for magnet wheels or
"MAGWHEELS" that gives us more pull towards the terrain. Also our upgrades should get exponentialy more expensive as we max out too fast, and
the double bonus hard worlds should not give us too many coins up front".

## 1. Before and after

| | Today | New rules |
|---|---|---|
| Air time for a flip to count, Alpine, gyro 1 / 8 | 0.55 s / 0.42 s | 1.03 s / 0.72 s |
| The same in the Crater | 0.50 s / 0.42 s | 2.40 s / 1.18 s |
| Maxed car, flat road then 20 degrees down, nitro, gas held (Alpine / Crater) | 0.81 / 1.97 turns | 0.32 / 0.69 turns (a flip counts at 0.78) |
| Flips in a skilled run, maxed (Alpine / Crater / Basalt) | 3.6 / 14.3 / 6.1 | 1.1 / 2.8 / 0.9 |
| Maxed car on Basalt, gas only, crash, restart | **2,519 coins a minute** | 0 |
| The same in the Crater / on Alpine | 136 / 128 | 17 / 134 |
| Skilled, maxed, coins a minute (Alpine / Crater / Basalt) | 463 / 1,192 / 1,398 | 394 / 745 / 720 |
| Fair, maxed, coins a minute (Alpine / Crater / Basalt) | 187 / 53 / 672 | 320 / 745 / 487 |
| Six upgrades maxed, skilled | 0.7 h, about 75 runs | 6.1 to 6.9 h, about 500 runs |
| Six upgrades maxed, fair | 1.4 to 2.2 h, 470 to 810 runs | 5.4 to 6.0 h, about 400 runs |
| All six at level 4 / level 6, skilled | 11 / 27 min | 14 / 96 min |
| All four MAGWHEELS levels after that | - | about 4 h more, either driver |

The user's report is confirmed. Two causes stand out:
- **The gyro is at full force from the first moment.** Even the stock one flips the car in half a second. A maxed engine makes jumps of
  0.55 s on ordinary crests, and gas is also "nose up", so simply driving on turns the car over.
- **A flip paid 60 coins on Basalt from the first metre.** Two flips and a crash took 3 seconds.

The engine matters mostly through speed, which makes the jumps longer. Its own kick at take-off is small: usually under 60 units and rarely
above 100, of a possible 320. Section 2 caps it anyway.

How far to trust this: the drivers are scripts with a human reaction time (80 to 250 ms), judgement errors and lapses. They compare rules
well enough. They do not predict a person's hours exactly, and "skilled" is not much richer than "fair" under the new rules. The road is the same
every run, so single table cells jump by 20% or more. The user's own play decides.

## 2. The gyro winds up

One function, `air_turn(gas, brake)`, runs once per substep while both wheels are off the ground:
- **Holding a direction** adds wind-up `g_spool` (0 to 16384). The turning force grows from 2 to 14 with the square of the wind-up. The peak is
  the same at every level.
- **Pressing against a spin the car already has** works at once (force 9). Catching the car is never slow, only starting a turn.
- **Letting go** loses the wind-up in 0.2 s and calms the spin. The other direction, or a wheel on the ground, sets the wind-up to zero.
- The fastest spin in the air is 250 (was 320), or 1.8 turns a second.
- **Take-off:** the wheels may carry at most 36 units of nose-up spin into a jump.

| Gyro level | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
|---|---|---|---|---|---|---|---|---|
| Wind-up per substep | 106 | 126 | 150 | 178 | 210 | 250 | 300 | 370 |
| Spin kept per substep with nothing held (of 1000) | 990 | 987 | 984 | 980 | 976 | 971 | 966 | 960 |
| Coins for a flip | 12 | 13 | 15 | 16 | 18 | 20 | 22 | 25 |

Per stage (Alpine / Crater / Basalt), the wind-up is multiplied by 100% / 45% / 105% and the force by 100% / 50% / 105%. This replaces
`STAGE_AIR_ADD`, which made the Crater's gyro stronger although its jumps last longest. Do not take the Crater's force below 50%: the first push
then rounds to zero, the car never turns, and holding the gas becomes the best way to drive there. Flips are rarer now, so each one pays more.

With everything at level 8, about one jump in three is long enough for a flip on every stage. With a stock gyro it is 1 or 2 in a hundred. On a
20 degree drop or a 10 degree bump, with nitro and the gas held, no combination of engine, gyro, suspension and nitro levels that was tried gives
a flip (6,912 runs, at most 0.72 turns).

**Show it:** a 12 px bar over the car while a direction is held in the air: `TIDE` while it fills, `GLOW` when full. Garage line for the gyro:
`FLIP 0.7S +25C`.

## 3. MAGWHEELS

A seventh row in TUNE with four levels: **10,000 / 20,000 / 40,000 / 80,000 coins**.

| Level | 1 | 2 | 3 | 4 |
|---|---|---|---|---|
| Pull on both wheels together, % of the stage's gravity | 50 | 75 | 100 | 125 |
| Extra grip on climbs | +3% | +6% | +9% | +12% |
| Gyro wind-up speed (heavy wheels) | 82% | 74% | 66% | 58% |

- **Pull:** on each wheel, square to the ground, fading to nothing 16 px away. None when the car leans more than about 55 degrees from the ground.
  It fades on steep faces and is zero above 67 degrees.
- **Cost while on:** 5 extra fuel a frame under gas, and the slower gyro.
- **On or off** in the garage: SELECT on the row. Buying switches them on. The row shows `ON` or `OFF`.
- **Saves:** slot 23 is the level (0 = none), slot 24 is on/off. Old saves read as "not bought".

What it does (maxed car, level 4 against off):
- A 20 degree drop on Alpine gives 0.05 s of air instead of 0.28 s; a 15 degree bump gives 0.15 s instead of 0.48 s.
- A 60 degree drop is unchanged (1.53 s against 1.60 s), so it does not hold the car on cliffs.
- A skilled run is 4 to 20% faster, and with a maxed car goes further on Alpine and Basalt (342 m instead of 237 m there).
- Flips vanish in the Crater (0 a run instead of 2.3). It then pays a skilled driver 15% less, and 35% less at upgrade level 6.
- Alpine pays about the same. Basalt pays a skilled driver 10 to 30% more; the fair one earns less there, because the car is faster.

So: magnets on for distance and speed, off for stunts and for the Crater. Levels 1 and 2 are the gentle ones.

## 4. Prices

Each level costs three times the one before.

| Step | 1-2 | 2-3 | 3-4 | 4-5 | 5-6 | 6-7 | 7-8 | One upgrade |
|---|---|---|---|---|---|---|---|---|
| Today | 25 | 65 | 145 | 290 | 540 | 920 | 1,500 | 3,485 |
| New | 25 | 75 | 225 | 675 | 2,000 | 6,000 | 18,000 | 27,000 |
| New, nitro | 30 | 90 | 270 | 800 | 2,400 | 7,000 | 20,000 | 30,590 |

All six: 21,215 today, 165,590 new. MAGWHEELS add 150,000. Stage, paint, hat and gear prices stay. Levels and coins already owned stay; only the
levels still to buy get dearer.

## 5. Hard stages pay for distance

- **The multiplier grows.** It is 1.0 up to 80 m, then rises by 0.1 every 35 m in the Crater (2.0 at 430 m) and every 12 m on Basalt (3.0 at
  320 m). It applies to coins, milestones, flips and air bonuses. `pay_coins()` carries the tenths over, so nothing is lost to rounding.
- **A bare start:** the first coin is at 40 m, and there is one coin instead of three per spot up to 150 m. The milestones at 50 m and 100 m pay
  nothing (show the distance without a coin amount).
- **The Crater's extra +2 per flip and +1 per air bonus go away.**
- **Milestones on every stage:** 5 / 8 / 12 / 16 coins from 0 / 200 / 500 / 1,000 m (was 5 / 10 / 18 / 30). They had become the largest income on
  long runs.

**Show it:** the pill under the bar reads `1.4X` and flashes when it rises. The title and garage say `UP TO 2X`; the end screen shows the
multiplier reached.

Quick restarts: quitting a hard stage within 12 s, over and over, at best earns 341 a minute with a maxed car, less than a skilled driver makes
on Alpine (394). That holds at every level tried. One thing is left: at level 5, holding only the gas happens to carry the car 269 m through the
Crater in 18 s, which pays 276 a minute against 236 for skilled Alpine. That is a real run and not a crash at the first hill, and steering pays
more there (359), so it stays.

## 6. Leaderboard

Ridge Run has one board and no pars, so there is nothing to recompute. Two rules:
- Coins keep giving 50 and 75 points on the hard stages from the start. Points are not money.
- A flip gives **800 points** (was 500), because flips are three to six times rarer.

The best tenth of skilled runs with a maxed car then starts at these scores (before, after): Alpine 9,000 and 9,800; Crater 34,700 and 27,400; Basalt
12,200 and 9,300. Old scores stay hard to beat but in reach, so the board is not reset.

## 7. For whoever builds it

- `/home/connor/work_logs/ridge_balance_prototype.patch` has the physics, prices and pay as measured here (`git apply` in the worktree). It has
  **no garage row, switch, bars or texts**. `upg_level`, `upg_cost`, `draw_tune_label` and the buying code still treat every index past 4 as the
  gyro, so index 6 needs its own branch before the cart is playable.
- The label is 45 px wide: start the MAGWHEELS pips at x = 63 with a pitch of 7, and put ON/OFF at x = 95. A five-digit price then still fits.
- The simulator is `console/tests/ridge_run_bots/`. `node console/tests/ridge_run_bots/measure.cjs [--cart file] [--parity] [air|coins|mag|career]`
  prints these tables. `--parity` checks that the fast JavaScript copy of the cart plays exactly like the console module; it does, for both
  versions.
- Worth a small test: no flip on a 20 degree drop or 10 degree bump at any level; gas-only on a hard stage under 150 coins a minute with a
  maxed car; MAGWHEELS level 4 under 0.1 s of air on the 20 degree Alpine drop and within 0.1 s of "off" on the 60 degree one; an old save keeps
  its levels and coins.
- If it feels wrong on the handheld, turn these first: `GYRO_WIND_TBL` (how long to hold), `STAGE_MULT_STEP` (how fast the hard stages start to
  pay), the last two prices.

## The gyro, second version (user playtest, 2026-12-22)

The user, on the version with a locked start: "The new gyro system SUCKS. It should not be hard locked until a certain amount of time, it should progressively affect the momentum more and more over time SMOOTHLY".

- **What was wrong.** The review's fix gave no turning force for the first 5/8 of the wind-up: 0.5 s of nothing with the first gyro, 0.25 s with the best. Pressing against a spin snapped, and whole-number rounding swallowed small pushes.
- **Now.** One curve: `force = GYRO_BASE + (GYRO_PEAK - GYRO_BASE) * w^2`, w from 0 to 1 as the wind-up fills. It starts at the first touch and grows smoothly. Spin is kept in 1/1024 units in the air (`g_angv_f`). The gyro still steadies the car at first and lets go as it winds up, which keeps gentle slopes from turning into backflips. A spin the other way is taken off in proportion to its speed.
- **Degrees turned after holding 0.1 / 0.2 / 0.3 / 0.4 / 0.5 / 0.6 s on Alpine:** first gyro 2 / 9 / 21 / 38 / 63 / 96, best gyro 2 / 9 / 24 / 52 / 101 / 167. The locked one: 0 / 0 / 0 / 0 / 0 / 0 and 0 / 0 / 0 / 10 / 64 / 130.
- **A flip on Alpine** takes about 0.93 s of air with the first gyro and 0.78 s with the best.
- **Given up on purpose:** a maxed car that keeps the gas down for the first 0.4 s of every jump can land on its roof on the first hills again (42 to 55 m on Alpine). Letting go, or a tap of the brake, prevents it.
- `ridge_run_balance_test` now checks the feel: the car answers within 0.1 s, only ever turns faster while a direction is held, and the push never jumps. The locked gyro is its control and fails.

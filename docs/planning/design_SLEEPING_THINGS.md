# Design: creatures, crates and crops that sleep with their land

**Status:** design only, 2026-12-25. Nothing here is built. It follows the regions of an endless block world (`console/core/console_vox_region.hpp`,
the guide's "Remembering what the player built").

## 1. The problem

A block world now remembers what the player changed, by region of 512 x 512 blocks. A cart also has things that are not blocks: a cow in a pen, a crate with
nine stacks of items, a wheat plant that was sown 40 minutes ago. Today the cart keeps them in its own save (64 slots) or in a blob (four of 128 KB), so
they are lost when they are too many, or when the land they stand on is far away and forgotten. The player would find the field again, but the wheat in it
gone, or still a seedling after a week away.

## 2. What an author should get

Three rules, and the fewest calls that give them.

1. **A thing belongs to a place.** Its piece is where it stands (16 x 16 columns); it is stored in the same region file as that piece's blocks, so it is as safe
   as the blocks (two copies, check sum, kill-safe, same limits) and it is loaded before the piece is shown.
2. **A thing sleeps when its piece leaves the window** and wakes when the piece comes back. While it sleeps it costs no cart time.
3. **The game does not run while the player is away, the cart catches up when it wakes.** Wheat does not grow at 100 million blocks: at waking the cart is told how
   many ticks passed, and works it out (`age += slept`), which is cheaper and exact.

## 3. The calls

All numbers are i64; a thing is a record of a kind, a place and four payload words.

| Call | Does |
|---|---|
| `thing_put(kind: i64, x: i64, y: i64, z: i64, a: i64, b: i64, c: i64, d: i64) -> i64` | Makes or replaces the thing of this kind at this block. Returns its id (1 or more), or 0 when the piece's table is full (64 things a piece, 8,192 a region). `kind` is 1 to 255 and means something to the cart only. |
| `thing_get(id: i64, field: i64) -> i64` | Field 0 kind, 1 x, 2 y, 3 z, 4 to 7 the payload words, 8 the ticks since it last ran. 0 for an id that is gone. |
| `thing_set(id: i64, field: i64, value: i64) -> i64` | Changes a payload word or moves the thing (field 1 to 3; it may cross into another piece). |
| `thing_del(id: i64) -> i64` | Removes it. A dead thing is not stored. |
| `thing_near(x: i64, z: i64, r: i64, kind: i64) -> i64` | Fills a list with the awake things of this kind within r blocks, nearest first; returns how many. The list is read with `thing_nth(i)`. |

An `@wake` function is the one new kind of function: `@wake fn woke(id: i64, kind: i64, slept: i64)` is called once for each thing when its piece enters the
window, after the blocks are in and before the first tick that sees it. This is where the wheat grows by `slept` ticks and where a cow is moved back from the
water it would otherwise stand in. A thing without an `@wake` simply wakes unchanged. At most 256 wakes run in a tick (the rest wait for the next: a piece with
more is rare, and the cart must not stall).

`vox_saved()` already says when it is safe; it counts things, because they are in the same regions. `thing_put` marks the region changed, so a cart writes
nothing for a field it only looked at. Things are changed by the cart, not by the land rule (`@land` cannot call `thing_put`: the land is made again, and a cow
made by the rule would be a second cow at every return; a wild spawn has to be a remembered change, not a rule, or be derived from the seed).

Why not "one big array in a blob": it would be written whole at every change (a region of 500 KB of blocks is rewritten when one crop grows, which the regions
avoid by changing only what changed), it cannot be loaded per piece, and a second thing store would need a second set of the safety proofs.

## 4. The file

The region payload gets a second section after the pieces, behind a format number (`"ER"` 2): per piece with things, its index delta, a count and per thing
`kind`, three coordinates inside the piece (x and z 4 bits each, y 7 bits), and the four payload words as varints, plus the tick of the last run. A format 1 file
is read as it is (no things). The same one-pass validation applies: ranges, ascending order, exact end, 2 MiB cap. Cost, by the same measure as the blocks:
a crop is 6 to 8 bytes, a cow about 12, a crate with nine stacks about 30; a farm of 500 crops is 4 KB.

## 5. Limits and what the player sees

- 64 things a piece, 8,192 a region: a full table makes `thing_put` return 0 and the cart says "too many animals here"; nothing stored is lost.
- A crate's contents are one thing with the payload words as an index into the cart's item table; a crate of more than four words is several things (one a stack) with the same
  coordinates, kind and slot number in `d`.
- Web and native store the same bytes, as for blocks (the proof of the same world applies).

## 6. Open questions

1. Is `@wake` enough, or does a cart also want `@sleep` (a creature that leaves a trail or closes its door at the moment its piece goes)? Proposal: no, the
   cart stores what it needs with `thing_set` while it runs.
2. Wild creatures: derived from the seed at waking (the cart rolls a hash of the piece and the time slept) or stored? Proposal: derived, so the player's
   world does not fill with stored wild things.
3. Whether `thing_near` is a native or a loop in Ember over `thing_get` (a few hundred things in 4 pieces make a loop cheap enough; a native keeps the tick free).

## 7. Order of work

1. The table in the piece and `thing_put/get/set/del`, with the region format 2 and its fuzz (a stranger's file must not read or write outside its memory).
2. `@wake` and the catch-up tick count.
3. `thing_near`.
4. The guide, the editor signatures, and a test with a field of crops, a crate and a cow: 200 kills of a save, a restart 100 million blocks out, native and web from the same data.

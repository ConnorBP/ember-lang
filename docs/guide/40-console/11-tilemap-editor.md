# Visual Tilemap Editor

Ember Pocket includes a built-in visual tilemap editor that reads and writes plain `.ember` source code
with zero VM changes. Maps live directly inside your cart as readable ASCII grids, so you can paint levels
visually, resize rooms, link tiles to sprites, and hot-swap changes live while the game runs.

For quick setup and the full native summary, see also [Ember Pocket](00-ember-pocket.md).

## 1. Opening the Map Panel

Open the tilemap editor in any of three ways:

- Click **Map** in the top toolbar (`#btnMap`).
- Press **Alt+M** from the code editor.
- Expand the **Map** panel (`#tilemapPanel`) in the bottom drawer.

When the panel opens, it scans every file in your cart (including multi-file projects) and selects the map
at your editor caret, or the first map in the cart if the caret is outside a map. Use the **Map** dropdown
in the panel header to switch between maps, **Jump to code** to move the editor cursor to the active map's
source line, or **+ New Map** to insert a ready-to-run map block at the top level.

## 2. Three Supported Tilemap Formats

The scanner (`EP.Tilemap`) recognizes three zero-VM-change source formats automatically. Pick whichever
fits your cart's style -- all three edit and round-trip cleanly in the visual canvas.

### Format 1: Canonical `// @map` Fenced Block

Wrap a map in `// @map NAME ...` and `// @map NAME end`. Inside the fence, place either a raw string grid
(`r"""..."""`) or a run of row-loader calls.

```
// @map <name> [<W>x<H>] [tile=<px>] [gen=1] [legend <entries...>]
```

- `<name>`: lowercase letter followed by up to 23 lowercase letters, digits, or `_`.
- `<W>x<H>`: grid dimensions (`2..64` each, `W * H <= 2048`).
- `tile=<px>`: tile size in pixels (`4..32`, default `8`), used for the `160x144` viewport guide and generated draw code.
- `gen=1`: marks a standalone generated block (created by **+ New Map**). Editing the grid, size, or legend regenerates the helper functions automatically.
- `legend`: space-separated entries in the form `<ch>=<id>:<col>[@<spr>][:<label>]`:
  - `<ch>`: single printable ASCII glyph (encode a space glyph as `SP`).
  - `<id>`: integer tile ID (`0..255`).
  - `<col>`: EP-16 palette index (`0..15`) used for fallback colored tiles.
  - `@<spr>`: optional sprite ID (`0..63`) so the canvas and generated draw code render that sprite live.
  - `:<label>`: optional human-readable name shown in the legend and status bar.

```ember
// @map courtyard 8x6 tile=8 gen=1 legend .=0:1:floor #=1:4:wall ~=2:15:water *=3:12:gem
global map_courtyard: u8[48] = [
    0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0,
    0,0,0,0,0,0,0,0
];
fn map_courtyard_load() {
    let raw: u8[] = r"""
########
#..*...#
#.~~...#
#..~~..#
#....*.#
########
""";
    let mut tx: i64 = 0;
    let mut ty: i64 = 0;
    let mut idx: i64 = 0;
    while (ty < 6) {
        let ch: i64 = raw[idx] as i64;
        idx += 1;
        if (ch == 10 || ch == 13) {
            if (tx > 0) { ty += 1; tx = 0; }
        } else if (tx < 8) {
            let mut v: i64 = 0;
            if (ch == 46) { v = 0; }
            else if (ch == 35) { v = 1; }
            else if (ch == 126) { v = 2; }
            else if (ch == 42) { v = 3; }
            map_courtyard[ty * 8 + tx] = v as u8;
            tx += 1;
        }
    }
}
fn map_courtyard_get(tx: i64, ty: i64) -> i64 {
    if (tx < 0 || tx >= 8 || ty < 0 || ty >= 6) { return -1; }
    return map_courtyard[ty * 8 + tx] as i64;
}
fn map_courtyard_set(tx: i64, ty: i64, v: i64) {
    if (tx < 0 || tx >= 8 || ty < 0 || ty >= 6) { return; }
    map_courtyard[ty * 8 + tx] = v as u8;
}
fn map_courtyard_draw(ox: i64, oy: i64) {
    for (let mut ty: i64 = 0; ty < 6; ty += 1) {
        let py: i64 = oy + ty * 8;
        if (py + 8 <= 0 || py >= 144) { continue; }
        let row: i64 = ty * 8;
        for (let mut tx: i64 = 0; tx < 8; tx += 1) {
            let px: i64 = ox + tx * 8;
            if (px + 8 <= 0 || px >= 160) { continue; }
            let t: i64 = map_courtyard[row + tx] as i64;
            if (t == 0) { color(1); rect(px, py, 8, 8); }
            else if (t == 1) { color(4); rect(px, py, 8, 8); }
            else if (t == 2) { color(15); rect(px, py, 8, 8); }
            else if (t == 3) { color(12); rect(px, py, 8, 8); }
        }
    }
}
// @map courtyard end
```

Click **+ New Map** to scaffold a `gen=1` block like the one above. Then call `map_<name>_load();` in
`@entry` (and `@on_reload` so edits hot-swap immediately) and `map_<name>_draw(ox, oy);` in `@on_tick`.

### Format 2: Row-Loader Function Calls

Any contiguous sequence of calls `fn_name(0, "..."); fn_name(1, "..."); ...` starting at row `0` with
equal-width double-quoted strings (at least 2 rows) is detected automatically -- no fence required.
Add an optional `// @map-legend` comment directly above row `0` to specify `tile=<px>` and custom colors,
sprite previews, or labels:

```ember
global corridor_grid: u8[24] = [
    0,0,0,0,0,0, 0,0,0,0,0,0,
    0,0,0,0,0,0, 0,0,0,0,0,0
];

fn set_corridor_row(ry: i64, row: u8[]) {
    for (let mut cx: i64 = 0; cx < 6; cx += 1) {
        corridor_grid[ry * 6 + cx] = row[cx];
    }
}

fn load_corridor() {
    // @map-legend tile=8 legend .=0:1:floor #=1:4:wall +=2:11:door
    set_corridor_row(0, "######");
    set_corridor_row(1, "#....+");
    set_corridor_row(2, "#....#");
    set_corridor_row(3, "######");
}
```

### Format 3: Raw String Grid (`// @map` Above `r"""..."""`)

Place a single `// @map NAME ...` header within three lines above any `r"""..."""` raw string literal
(outside `sprite()`, `zsprite()`, and `music()` calls) with no `end` marker needed:

```ember
fn count_walls_in_room() -> i64 {
    // @map mini_room 6x4 tile=8 legend .=0:1:floor #=1:4:wall
    let raw: u8[] = r"""
######
#....#
#..#.#
######
""";
    let mut walls: i64 = 0;
    for (let mut i: i64 = 0; i < 28; i += 1) {
        if (raw[i] == 35) { walls += 1; }
    }
    return walls;
}
```

## 3. Editing Tools & Controls

### Drawing and transform toolbar

| Tool / Action | Shortcut | Behavior |
|---|---|---|
| **Pen** | `P` | Paint individual tiles or drag a continuous stroke. |
| **Erase** | `X` | Paint with the erase glyph (the first legend tile, usually `.`). |
| **Line** | `L` | Drag (or press `Space`/`Enter` twice on keyboard) to draw a straight tile line. |
| **Rect** | `R` | Draw a rectangle outline, or a solid rectangle when **Filled** is toggled on. |
| **Fill** | `G` | Flood-fill a contiguous region of matching tiles. |
| **Pick** | `I` | Sample the tile under the cursor as the active brush (also **Right-click** or **Alt+Click**). |
| **Flip H** / **Flip V** | `H` / `V` | Mirror the entire map horizontally or vertically. |
| **Shift** (`<` `>` `^` `v`) | `Shift+Arrow` | Wrap-shift the whole map by one tile in any direction. |

### View toggles, zoom, and navigation

- **Grid** (`#`): toggle crisp cell grid lines over the tiles.
- **`160x144`**: toggle the Ember Pocket screen viewport guide (shows how many tiles fit on one 160 x 144 frame at the current `tile=<px>` size).
- **Sprites**: toggle live sprite rendering for any legend entry that has an `@<spr>` sprite ID defined in the cart (including multi-file sprite sheets). When off or unassigned, tiles render in their EP-16 palette color and glyph.
- **Zoom & Pan**: click `-` / `+` / **Fit**, press `-` / `+` / `=`, hold `Ctrl` + scroll wheel, or pinch with two fingers on touch. Pan by middle-dragging, scrolling the mouse wheel, or dragging with two fingers.
- **Keyboard drawing**: focus the canvas and move with **Arrow** keys; press **Space** or **Enter** to paint (or start/finish **Line** and **Rect**); press `[` and `]` to cycle legend tiles; press **Escape** to cancel an active stroke or close the New Map form.
- **Undo / Redo**: click **Undo** / **Redo** or press **Ctrl+Z** / **Ctrl+Shift+Z** (**Ctrl+Y**). Press **Ctrl+S** to trigger an immediate compile.

### Legend editor and resizing

- **Tiles bar**: click any tile chip to select it as your brush. Click **+ Add Tile** to append a new free ASCII glyph to the legend.
- **Inline tile editor**: edit the selected tile's **Glyph**, **Color** (EP-16 palette 0..15), **Sprite** ID (`-1` for none, or `0..63`), and **Label**, then click **Apply tile**. Changing a glyph rewrites every matching cell in the map.
- **Resize footer**: set **W** (`2..64`), **H** (`2..64`, `W * H <= 2048`), and **Tile px** (`4..32`), then click **Resize**. Expanding fills new cells with the erase glyph; shrinking crops from the right and bottom.

## 4. Lossless Round-Tripping & Hot Reload

The editor treats your `.ember` source text as the single source of truth:

- Every finished stroke, transform, resize, or legend edit writes once into the editor history as a single
  undoable step (`tilemap`, or `tilemap-new` for **+ New Map**), triggering the console's normal hot-swap.
- For hand-written fenced, raw-string, and row-loader maps, only the tile grid (and header/legend comment
  when metadata changed) is rewritten. Surrounding code, indentation, comments, and extra arguments on
  row-loader calls stay untouched.
- For `gen=1` maps, resizing or editing the legend regenerates the `global` array and `load`/`get`/`set`/`draw`
  functions cleanly between the `// @map` fences.
- Call your map loader from both `@entry` and `@on_reload` so every tile painted in the Map panel appears
  on screen right away without resetting your game state.

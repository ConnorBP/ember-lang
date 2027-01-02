/* EP.Editor: textarea + highlight overlay + gutter + inline diagnostics + hints (spec 4.B.8).
 * Everything that comes from source text or a diagnostic message is inserted with textContent, or escaped
 * character by character before it is placed in the highlight overlay. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});

  const ERROR_KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal', 'import']);
  const MID = '\u00b7';

  // Cheat-sheet table (spec 2.5), also used for highlighting and hints.
  const NATIVES = [
    ['cls', 'cls(c: i64)', 'fill the screen with colour c (ignores the camera)'],
    ['color', 'color(c: i64)', 'set the pen colour (0..15)'],
    ['pset', 'pset(x: i64, y: i64, c: i64)', 'one pixel with colour c'],
    ['pget', 'pget(x: i64, y: i64) -> i64', 'colour index at a pixel (0 off-screen)'],
    ['sget', 'sget(id: i64, x: i64, y: i64) -> i64', 'one pixel of sprite id as it was defined: its colour 0..15, or -1 where it is clear, outside the sprite or the sprite is empty; also in a @shader'],
    ['rect', 'rect(x: i64, y: i64, w: i64, h: i64)', 'filled rectangle in the pen colour'],
    ['rectb', 'rectb(x: i64, y: i64, w: i64, h: i64)', '1-pixel rectangle outline'],
    ['line', 'line(x0: i64, y0: i64, x1: i64, y1: i64)', 'line in the pen colour, both ends included'],
    ['circ', 'circ(x: i64, y: i64, r: i64)', 'filled circle'],
    ['circb', 'circb(x: i64, y: i64, r: i64)', 'circle outline'],
    ['sprite', 'sprite(data: u8[], id: i64) -> i64', 'define sprite id (0..63) from hex art; 1 ok, 0 rejected'],
    ['spr', 'spr(id: i64, x: i64, y: i64, flags: i64)', 'draw a sprite; flags: 1 flip-x, 2 flip-y, 4 double size'],
    ['spr_fit', 'spr_fit(id: i64, x: i64, y: i64, w: i64, h: i64, flags: i64)', 'draw a sprite w pixels wide and h pixels high, for things that come nearer; flags: 1 flip-x, 2 flip-y, 8 every second pixel only'],
    ['cursor', 'cursor(x: i64, y: i64)', 'move the text cursor (also the newline column)'],
    ['textscale', 'textscale(s: i64)', 'text scale 1..4'],
    ['text', 'text(s: u8[]) -> i64', 'draw text at the cursor; returns the new cursor x'],
    ['textw', 'textw(s: u8[]) -> i64', 'pixel width of a text at the current scale'],
    ['num', 'num(v: i64) -> i64', 'draw a decimal number at the cursor; returns the new cursor x'],
    ['numz', 'numz(v: i64, digits: i64) -> i64', 'zero-padded number (digits 1..19)'],
    ['pal', 'pal(c: i64, to: i64)', 'draw colour c as colour "to" from now on'],
    ['palreset', 'palreset()', 'undo every pal() remap'],
    ['camera', 'camera(x: i64, y: i64)', 'subtract (x, y) from later draw positions'],
    ['btn', 'btn(b: i64) -> bool', 'is button b held this tick'],
    ['btnp', 'btnp(b: i64) -> bool', 'was button b pressed this tick'],
    ['stick', 'stick(n: i64, axis: i64) -> i64', 'analog stick n (0 left, 1 right), axis 0 X or 1 Y: -127..127, 0 inside the deadzone'],
    ['voice', 'voice(wave: i64, vol: i64)', 'voice for later tones: wave 0..4 (+ 8: soft, swells and fades), volume 0..15'],
    ['tone', 'tone(f0: i64, f1: i64, ms: i64)', 'queue a note sliding from f0 to f1 Hz'],
    ['beep', 'beep(f: i64, ms: i64)', 'a steady note'],
    ['rnd', 'rnd(n: i64) -> i64', 'random integer in [0, n)'],
    ['seed', 'seed(s: i64)', 'reseed the random generator'],
    ['frame', 'frame() -> i64', 'ticks since the last cold start'],
    ['save', 'save(slot: i64, v: i64)', 'store an int in slot 0..63 (LAST EMBER keeps its best score in slot 0)'],
    ['load', 'load(slot: i64) -> i64', 'read a saved slot'],
    ['trace', 'trace(s: u8[])', 'append a line to the Log panel'],
    ['tracen', 'tracen(v: i64)', 'append a number to the Log panel'],
    ['zmode', 'zmode(m: i64)', 'depth test mode, bit flags: 1 write, 2 front, 4 behind, 8 no colour; 0 = off'],
    ['zclear', 'zclear(z: i64)', 'fill the depth buffer with z (0..255) and zero the hidden count'],
    ['zdepth', 'zdepth(z: i64)', 'pen depth for later draws: a constant z'],
    ['ztent', 'ztent(x: i64, z: i64, kl: i64, kr: i64)', 'pen depth z at column x, falling kl/16 per pixel left and kr/16 right'],
    ['zsprite', 'zsprite(data: u8[], id: i64) -> i64', 'depth map for sprite id (digits 0-f are nearer offsets); 1 ok, 0 rejected'],
    ['zget', 'zget(x: i64, y: i64) -> i64', 'stored depth at a pixel (0 off-screen)'],
    ['zhidden', 'zhidden() -> i64', 'pixels of tested draws that were behind the buffer since zclear'],
    ['backlight', 'backlight(level: i64)', 'screen backlight 0..100 (100 = normal); dims every colour; kept on hot swap, Reset restores 100'],
    ['light', 'light(level: i64)', 'light level 0..100 for what you draw next, whatever the backlight (-1 = follow the backlight); call light(-1) before cls'],
    ['palette', 'palette(data: u8[]) -> i64', 'set all 16 colours and their glow from a text of 16 RRGGBB[*0-6][:NAME]; 1 ok, 0 bad text (one Log line, nothing changes)'],
    ['palette_fade', 'palette_fade(data: u8[], t: i64) -> i64', 'show the mix of the palette() colours (t 0) and data (t 256), t clamped; the base never moves'],
    ['palette_set', 'palette_set(i: i64, rgb: i64)', 'show 0xRRGGBB in slot i & 15 until the next palette() or palette_fade()'],
    ['palette_ui', 'palette_ui(slot: i64) -> i64', 'the slot of this game\'s colours to use where a console screen uses slot (a readable colour in any palette)'],
    ['music', 'music(tune: u8[]) -> i64', 'play a tune text (a ~ in the lead row slides into the next note); 1 = playing, 0 = rejected (one Log line; the old music plays on)'],
    ['music_stop', 'music_stop()', 'stop and forget the tune'],
    ['music_pause', 'music_pause(on: i64)', 'freeze (1) or resume (0) the music'],
    ['music_volume', 'music_volume(v: i64)', 'music loudness 0..15; effects unchanged'],
    ['music_duck', 'music_duck(ms: i64)', 'rest the arpeggio and drums for ms'],
    ['music_pos', 'music_pos() -> i64', 'the step played last, or -1'],
    ['music_lane', 'music_lane(lane: i64, vol: i64)', 'scale/mute lane 0..4 (lead/bass/arp/drums/pad, -1 all) to vol 0..15 (-1 reset)'],
    ['music_filter', 'music_filter(lane: i64, cut: i64, res: i64)', 'filter lane 0..2 (lead/bass/arp, -1 all) to cut 20..20000 Hz, res 0..15; (0, 0) off, cut < 0 back to the tune'],
    ['music_tempo', 'music_tempo(tps: i64)', 'live ticks per step 2..30 (0 restores tune default)'],
    ['music_transpose', 'music_transpose(semi: i64, mode: i64)', 'shift pitch -24..24 semitones; remap mode 0..7 (-1 default)'],
    ['music_vary', 'music_vary(lane: i64, every: i64, for_bars: i64, mode_seed: i64)', 'override vary for lane 0..3 (every 0 off, -1 reset; mode 0..4 or ((seed+1)<<3)|mode)'],
    ['music_section', 'music_section(name: u8[], quantized: i64) -> i64', 'switch section ("main", named, or "" order); 1 quantized bar swap'],
    ['music_queue', 'music_queue(tune: u8[]) -> i64', 'queue a tune text to start cleanly on next bar boundary'],
    ['music_cue', 'music_cue(tune: u8[], quantized: i64) -> i64', 'play a one-shot stinger tune and resume main tune cleanly'],
    ['runtime_version', 'runtime_version() -> i64', 'console runtime version code (MAJOR*10000 + MINOR*100 + PATCH)'],
    ['runtime_draw_version', 'runtime_draw_version(x: i64, y: i64) -> i64', 'draw the current runtime version string (e.g. v1.3.0) at (x, y)'],
    ['lb_available', 'lb_available() -> i64', '1 when running a game of the Market online with leaderboards enabled, else 0'],
    ['lb_status', 'lb_status() -> i64', 'leaderboard request state: 0 idle, 1 loading, 2 ready, 3 error'],
    ['lb_board', 'lb_board(name: u8[]) -> i64', 'select active leaderboard board name (1..16 [a-z0-9_-], default "main")'],
    ['lb_fetch', 'lb_fetch(board: u8[]) -> i64', 'fetch top scores for board ("" keeps current board); 1 queued, 0 busy/offline'],
    ['lb_submit', 'lb_submit(tag: u8[], score: i64) -> i64', 'submit score with 3..8 char player tag [A-Z0-9_-]; 1 queued, 0 rejected'],
    ['lb_count', 'lb_count() -> i64', 'number of leaderboard entries loaded (0..50)'],
    ['lb_rank', 'lb_rank(idx: i64) -> i64', '1-based rank of entry idx (0 if out of range)'],
    ['lb_score', 'lb_score(idx: i64) -> i64', 'integer score of entry idx (0 if out of range)'],
    ['lb_draw_name', 'lb_draw_name(idx: i64, x: i64, y: i64) -> i64', 'draw the player tag for entry idx at (x, y); returns new cursor x'],
    ['lb_name_char', 'lb_name_char(idx: i64, pos: i64) -> i64', 'ASCII code of character pos in entry idx player tag (0 out of range)'],
    ['lb_my_rank', 'lb_my_rank() -> i64', '1-based rank returned by your last lb_submit() (0 if none)'],
    ['vox_new', 'vox_new(sx: i64, sy: i64, sz: i64) -> i64', 'make an empty block world (sx, sz 16..256, sy 16..64, at most 4,194,304 cells); returns the cell count, 0 if refused'],
    ['vox_get', 'vox_get(x: i64, y: i64, z: i64) -> i64', 'the block at a cell: 0 air, 0 above the world, -1 beside or below it'],
    ['vox_set', 'vox_set(x: i64, y: i64, z: i64, id: i64) -> i64', 'put block id (0..127); returns the old block, -1 if nothing was written'],
    ['vox_box', 'vox_box(a: i64, b: i64, id: i64, over: i64) -> i64', 'fill the box between cells a and b (x | y << 8 | z << 16); over -1 fills all, 0..127 replaces only that block; returns cells changed'],
    ['vox_ball', 'vox_ball(c: i64, r: i64, id: i64, over: i64) -> i64', 'fill a ball of radius r (quarter blocks, 0..64) around cell c; returns cells changed'],
    ['vox_tex', 'vox_tex(art: u8[], t: i64) -> i64', 'texture t (0..159) from 8x8 hex art, a dot is a hole; 1 ok, 0 rejected'],
    ['vox_block', 'vox_block(id: i64, side: i64, top: i64, flags: i64)', 'how block id (1..127) looks: side texture, top texture, flags 1 liquid, 2 glow, 4 holes, 8 not a target, 4..7 emit, 8..13 shape'],
    ['vox_cam', 'vox_cam(x: i64, y: i64, z: i64)', 'the eye in 1/256 block, kept inside the world'],
    ['vox_look', 'vox_look(yaw: i64, pitch: i64, dist: i64, flags: i64)', 'yaw 4096 to a turn, pitch -1000..1000 (up positive), view distance 4..32 blocks (shader sprite_dist 4..128), flag 1 far hills'],
    ['vox_sky', 'vox_sky(high: i64, low: i64, night: i64, lamp: i64)', 'sky colours (overhead, horizon and fog), night 0..15, lantern radius in 1/256 block'],
    ['vox_mark', 'vox_mark(cell: i64, crack: i64, c: i64)', 'outline one cell in colour c with cracks 0..8; cell -1 clears it'],
    ['vox_draw', 'vox_draw() -> i64', 'draw the view over the whole screen (160x72 rays); 1, or 0 with no world'],
    ['vox_pick', 'vox_pick(reach: i64) -> i64', 'what the crosshair points at within reach (1/256 block): cell + (face << 24), or -1'],
    ['vox_at', 'vox_at(x: i64, y: i64, z: i64)', 'where the next vox_spr stands (the middle of its feet)'],
    ['vox_spr', 'vox_spr(id: i64, w: i64, h: i64, flags: i64) -> i64', 'an upright picture in the world (id 0..63 sprite, 64..223 texture), hidden by blocks; returns pixels drawn'],
    ['vox_icon', 'vox_icon(id: i64, x: i64, y: i64, flags: i64)', 'block id as an 8x8 icon at screen x, y (flag 1: 16x16)'],
    ['body_set', 'body_set(i: i64, x: i64, y: i64, z: i64)', 'put body i (0..47) at a place in 1/256 block, feet at y, at rest'],
    ['body_size', 'body_size(i: i64, w: i64, h: i64, flags: i64)', 'size in 1/256 block; flags 1 steps up, 2 careful, 4 floats, 8 no weight, 16 curtain, 32 carried by running liquid'],
    ['body_vel', 'body_vel(i: i64, vx: i64, vy: i64, vz: i64)', 'speed in 1/4096 block a tick'],
    ['body_step', 'body_step(i: i64) -> i64', 'one tick of weight and collision; bits 1 ground, 2 hit x, 4 hit z, 8 head, 16 wet, 32 eyes wet, 64 stepped up, fallen quarter blocks from bit 8'],
    ['body_get', 'body_get(i: i64, what: i64) -> i64', '0..2 place, 3..5 speed (1/4096), 6 block underfoot, 7 on ground'],
    ['vox_light', 'vox_light(x: i64, y: i64, z: i64) -> i64', 'light of an air cell: lamp bits 0..3, sky bits 4..6; 0 for a block, -1 outside'],
    ['vox_relight', 'vox_relight() -> i64', 'work off owed light (100,000 units at most); 1 when all lit'],
    ['vox_base', 'vox_base()', 'start recording changes to the world, for vox_pack'],
    ['vox_tidy', 'vox_tidy() -> i64', 'pack one changed chunk; returns chunks left'],
    ['vox_pack', 'vox_pack(dst: u8[], at: i64) -> i64', 'write the changes from byte at; the end, minus the end needed, or -(2^40) when untidy'],
    ['vox_unpack', 'vox_unpack(src: u8[], at: i64) -> i64', 'read what vox_pack wrote, checked first; the end, or -1'],
    ['vox_path', 'vox_path(cell: i64, r: i64) -> i64', 'walk field toward a cell within r (1..24) blocks; places reached'],
    ['vox_toward', 'vox_toward(x: i64, y: i64, z: i64) -> i64', 'next cell to step to, or -1'],
    ['blob_save', 'blob_save(data: u8[], arg: i64) -> i64', 'hand bytes to the host: arg = slot 0..3 + 16 * length (at most 131072); save number or 0'],
    ['blob_load', 'blob_load(dst: u8[], slot: i64) -> i64', 'stored length, 0 none, minus the length if dst is too small'],
    ['blob_info', 'blob_info(slot: i64, what: i64) -> i64', '0 state (0 none or not readable yet, 1 writing, 2 stored, 3 failed, 4 damaged), 1 length, 2 save number'],
    ['pad_caps', 'pad_caps() -> i64', 'what the player holds: 1 left stick, 2 right stick, 4 X Y, 8 shoulders, 16 triggers, 32 D-pad, 64 clicks, 128 keyboard, 256 mouse, 512 touch'],
    ['leaving', 'leaving() -> i64', '1 while the console waits for the game to save before closing it'],
    ['gpu', 'gpu() -> i64', '0 the console draws shaders itself (use vox_draw), 1 a graphics chip draws them, 2 it does but the world is still being sent'],
    ['away', 'away(d: i64)', 'what is drawn next stands d away (1/256 block): land a shader drew nearer covers it; away(-1) ends it'],
    ['vox_view', 'vox_view() -> i64', 'the camera of this tick is known without vox_draw (a shader draws the world), so vox_spr and vox_pick work; 1 when there is a world'],
    ['at', 'at(x: i64, y: i64, z: i64) -> i64', 'a place for vox_box, vox_ball, vox_mark, vox_path: x and z 28 bits each (-134,217,728 to 134,217,727), y 0 to 126; the same numbers as always in a vox_new world inside 0..255'],
    ['vox_endless', 'vox_endless(seed: i64) -> i64', 'an endless world instead of vox_new: a window of 256 x 256 columns that follows the camera; an @land function makes each 16 x 16 piece'],
    ['vox_ready', 'vox_ready() -> i64', 'how many blocks around the camera have their cells made (up to about 128); 0 while light is owed and in a world from vox_new'],
    ['vox_face', 'vox_face() -> i64', 'the face the last vox_pick found: 0 -x, 1 +x, 2 bottom, 3 top, 4 -z, 5 +z'],
    ['far', 'far(h: i64, block: i64) -> i64', 'what an @far function returns for a cell of 4 x 4 blocks: h is 1 plus the y of its highest block, block its id'],
    ['vox_saved', 'vox_saved() -> i64', 'in an endless world: 0 when everything the player changed is safely stored, else bits: 1 changes are waiting or being written, 2 the store is full or refuses them (they stay in memory and are tried again), 4 a stored region is damaged and not overwritten, 8 some changes could not be kept, 16 the game\'s world files reached their total (new regions are not stored)'],
    ['vox_unsaved', 'vox_unsaved(x: i64, z: i64) -> i64', 'in an endless world: for how many ticks the land at block (x, z) (its region of 512 x 512 blocks) has changes that are not stored yet: 0 when all of it is stored, 1 << 40 when that land cannot be stored (its file is damaged). What you changed there t ticks ago is stored when the answer is t or less'],
    ['vox_world', 'vox_world(id: i64) -> i64', 'the number the next vox_endless world is stored under (default: its seed); call it before vox_endless. Returns 1'],
    ['vox_world_erase', 'vox_world_erase(id: i64) -> i64', 'forgets everything stored for world id (the world in play starts again from the land rule); returns 1'],
    ['vox_flow', 'vox_flow(source: i64, running: i64, how: i64, meets: i64) -> i64', 'from now on the block source runs as the block running (water that goes down hills and fills hollows, slag): two liquids at most, after vox_new or vox_endless; how: blocks on flat ground 1..7 | ticks a block << 4 | largest hollow << 12 | channel << 24 | pond that runs out << 28 | bit 40 tell every arrival; meets: other source | block both make << 8. Returns 1, or 0 with a log line'],
    ['vox_level', 'vox_level(x: i64, y: i64, z: i64) -> i64', 'what runs in the cell: 0 nothing, else the height in eighths (1..8) + 16 when it falls + 32 for a source, the way it runs << 8'],
    ['vox_land', 'vox_land(n: i64) -> i64', 'the land rule the next vox_endless world is held at: land nobody has changed there is made with rule n (at most the game\'s newest), so a world keeps the land it was made with; 0 is the newest. Call it before vox_endless. Returns 1'],
    ['vox_dip', 'vox_dip(x: i64, y: i64, z: i64) -> i64', 'a bucket dipped into the cell: the source\'s block, or 0. Running water is taken without loss; a still body gives one source unless two others stand beside it'],
    ['flow_next', 'flow_next() -> i64', 'the next place (a vox_at place) where running liquid washed a plant away, made a block, or came to (bit 40 of how); -1 for none. Ask until -1'],
    ['flow_was', 'flow_was() -> i64', 'what stood at the place flow_next just gave (0: free air)'],
    ['vox_sun', 'vox_sun(x: i64, y: i64, z: i64) -> i64', 'the direction towards the light that throws shadows, in thousandths of a unit (only the ratios count); call it once a tick: it works one slice of the sun map and returns 1 once a map is ready, 0 before. A shader reads the map with vox_sunlit(h)'],
    ['vox_world_count', 'vox_world_count() -> i64', 'how many worlds this game has stored (for a menu of saved worlds); -1 until the store has answered (ask again next tick), 0 when nothing is stored or there is no store'],
    ['vox_world_nth', 'vox_world_nth(i: i64) -> i64', 'the number of the i-th stored world, the smallest first (0 past the end); ask vox_world_count first'],
    ['vox_model', 'vox_model(m: i64, lo: i64, hi: i64, tex: i64)', 'adds a box to model m (0..7, 16 boxes each): corners in sixteenths of a block from the foot, x | y << 8 | z << 16 each plus 128; tex: side | top << 8, plus 65536 for a box that glows; both corners negative forget the model'],
    ['vox_body', 'vox_body(m: i64, turn: i64, light: i64) -> i64', 'draws model m where vox_at says, turned (yaw | pitch << 16 | roll << 32, 4096 to a turn), light 0..100; every pixel has its own distance, land in front hides it; returns the pixels drawn'],
    ['thing_put', 'thing_put(kind: i64, x: i64, y: i64, z: i64, a: i64, b: i64, c: i64, d: i64) -> i64', 'in an endless world: makes (or, for the same kind, block and d, replaces) a thing kept with the land it stands on; kind 1 to 255 means something to the game only. Returns its id (1 or more), or 0 when the piece is not here or its table is full (64 things a piece, 8,192 a region)'],
    ['thing_get', 'thing_get(id: i64, field: i64) -> i64', 'field 0 kind, 1 to 3 the block, 4 to 7 the four words, 8 the ticks since it last ran (what it slept); 0 for an id that is gone'],
    ['thing_set', 'thing_set(id: i64, field: i64, value: i64) -> i64', 'changes a word (4 to 7), the ticks since it ran (8) or moves it (1 to 3: into a piece that is here and has room); returns 1, or 0 when refused'],
    ['thing_del', 'thing_del(id: i64) -> i64', 'removes a thing; returns 1, or 0 when it was gone'],
    ['thing_near', 'thing_near(x: i64, z: i64, r: i64, kind: i64) -> i64', 'lists the awake things of this kind (0: any) within r blocks, nearest first then by id; returns how many; read the list with thing_nth'],
    ['thing_nth', 'thing_nth(i: i64) -> i64', 'the id of the i-th thing of the last thing_near (0 past the end)']
  ];
  const MATH = [
    ['sqrt', 'sqrt(x: f32) -> f32', 'square root'],
    ['sin', 'sin(x: f32) -> f32', 'sine (radians)'],
    ['cos', 'cos(x: f32) -> f32', 'cosine (radians)'],
    ['tan', 'tan(x: f32) -> f32', 'tangent (radians)'],
    ['atan', 'atan(x: f32) -> f32', 'arc tangent'],
    ['atan2', 'atan2(y: f32, x: f32) -> f32', 'angle of the point (x, y)'],
    ['exp', 'exp(x: f32) -> f32', 'e to the power x'],
    ['log', 'log(x: f32) -> f32', 'natural logarithm'],
    ['floor', 'floor(x: f32) -> f32', 'round down'],
    ['ceil', 'ceil(x: f32) -> f32', 'round up'],
    ['abs', 'abs(x: f32) -> f32', 'absolute value'],
    ['round', 'round(x: f32) -> f32', 'round to the nearest whole number'],
    ['pow', 'pow(x: f32, y: f32) -> f32', 'x to the power y'],
    ['fmod', 'fmod(x: f32, y: f32) -> f32', 'remainder of x / y'],
    ['min_f32', 'min_f32(a: f32, b: f32) -> f32', 'the smaller of two f32 numbers'],
    ['max_f32', 'max_f32(a: f32, b: f32) -> f32', 'the larger of two f32 numbers'],
    ['clamp_f32', 'clamp_f32(x: f32, lo: f32, hi: f32) -> f32', 'x limited to lo..hi'],
    ['lerp_f32', 'lerp_f32(a: f32, b: f32, t: f32) -> f32', 'linear interpolation from a to b'],
    ['sqrt_f64', 'sqrt_f64(x: f64) -> f64', 'square root'],
    ['sin_f64', 'sin_f64(x: f64) -> f64', 'sine (radians)'],
    ['cos_f64', 'cos_f64(x: f64) -> f64', 'cosine (radians)'],
    ['tan_f64', 'tan_f64(x: f64) -> f64', 'tangent (radians)'],
    ['asin_f64', 'asin_f64(x: f64) -> f64', 'arc sine'],
    ['acos_f64', 'acos_f64(x: f64) -> f64', 'arc cosine'],
    ['atan_f64', 'atan_f64(x: f64) -> f64', 'arc tangent'],
    ['atan2_f64', 'atan2_f64(y: f64, x: f64) -> f64', 'angle of the point (x, y)'],
    ['exp_f64', 'exp_f64(x: f64) -> f64', 'e to the power x'],
    ['log_f64', 'log_f64(x: f64) -> f64', 'natural logarithm'],
    ['log2_f64', 'log2_f64(x: f64) -> f64', 'base 2 logarithm'],
    ['log10_f64', 'log10_f64(x: f64) -> f64', 'base 10 logarithm'],
    ['floor_f64', 'floor_f64(x: f64) -> f64', 'round down'],
    ['ceil_f64', 'ceil_f64(x: f64) -> f64', 'round up'],
    ['round_f64', 'round_f64(x: f64) -> f64', 'round to the nearest whole number'],
    ['trunc_f64', 'trunc_f64(x: f64) -> f64', 'drop the fraction'],
    ['abs_f64', 'abs_f64(x: f64) -> f64', 'absolute value'],
    ['pow_f64', 'pow_f64(x: f64, y: f64) -> f64', 'x to the power y'],
    ['fmod_f64', 'fmod_f64(x: f64, y: f64) -> f64', 'remainder of x / y'],
    ['hypot_f64', 'hypot_f64(x: f64, y: f64) -> f64', 'Euclidean distance sqrt(x*x + y*y)'],
    ['min_f64', 'min_f64(a: f64, b: f64) -> f64', 'the smaller of two numbers'],
    ['max_f64', 'max_f64(a: f64, b: f64) -> f64', 'the larger of two numbers'],
    ['clamp_f64', 'clamp_f64(x: f64, lo: f64, hi: f64) -> f64', 'x limited to lo..hi'],
    ['lerp_f64', 'lerp_f64(a: f64, b: f64, t: f64) -> f64', 'linear interpolation from a to b'],
    ['abs_i64', 'abs_i64(x: i64) -> i64', 'absolute value'],
    ['min_i64', 'min_i64(a: i64, b: i64) -> i64', 'the smaller of two integers'],
    ['max_i64', 'max_i64(a: i64, b: i64) -> i64', 'the larger of two integers'],
    ['clamp_i64', 'clamp_i64(x: i64, lo: i64, hi: i64) -> i64', 'x limited to lo..hi'],
    ['sign_i64', 'sign_i64(x: i64) -> i64', 'sign of an integer (-1, 0, or 1)'],
    ['f64_bits', 'f64_bits(x: f64) -> u64', 'IEEE-754 bit pattern of an f64 (one pattern for every NaN)'],
    ['f64_from_bits', 'f64_from_bits(b: u64) -> f64', 'f64 with the given IEEE-754 bit pattern'],
    ['f32_bits', 'f32_bits(x: f32) -> u64', 'IEEE-754 bit pattern of an f32 (low 32 bits; one pattern for every NaN)'],
    ['f32_from_bits', 'f32_from_bits(b: u64) -> f32', 'f32 with the given low 32 IEEE-754 bits']
  ];

  // The functions of a cart that has an @shader (docs/guide/40-console/20-gpu-shaders.md). Not in NATIVES: they need a shader function to mean anything.
  const SHADER_FNS = [
    ['shade', 'shade(shader) or shade(x, y, w, h, shader)', 'run a function marked @shader for every pixel of the screen or of a rectangle, on the GPU'],
    ['lit', 'lit(colour: i64, brightness: i64) -> i64', 'what a shader returns: a palette colour with a brightness 0..100 (a negative return leaves the pixel as it was)'],
    ['dither', 'dither(x: f32, y: f32) -> f32', 'an ordered-dither threshold 0..1 for the pixel, for fog and fades'],
    ['before', 'before(x: i64, y: i64) -> i64', 'in a shader: the colour 0..15 of this pixel in the picture shown at the end of the tick before (0 at the first tick), sprites and text included'],
    ['fill', 'fill(grid)', 'in your tick: fill the grid made by a `@grid(w, h) @shader fn name(x: i64, y: i64) -> i64` once for every cell (all fills of a tick run first, then the pictures read them with name[x, y])'],
    ['before_light', 'before_light(x: i64, y: i64) -> i64', 'in a shader: the light 0..100 of this pixel in the picture shown at the end of the tick before (0 at the first tick; 100 where it had no light of its own)'],
    ['fract', 'fract(x: f32) -> f32', 'the part of x after the point'],
    ['mix', 'mix(a: f32, b: f32, t: f32) -> f32', 'a + (b - a) * t'],
    ['normalize', 'normalize(v: vec3) -> vec3', 'the same direction, one long (also for vec2)'],
    ['cross', 'cross(a: vec3, b: vec3) -> vec3', 'the vector at right angles to both'],
    ['dot', 'dot(a: vec3, b: vec3) -> f32', 'how far two vectors point the same way (also for vec2)'],
    ['length', 'length(v: vec3) -> f32', 'the length of a vector (also for vec2)'],
    ['sin', 'sin(x: f32) -> f32', 'sine of x in radians (exact enough up to about 500,000)'],
    ['cos', 'cos(x: f32) -> f32', 'cosine of x in radians'],
    ['tan', 'tan(x: f32) -> f32', 'tangent of x in radians'],
    ['atan2', 'atan2(y: f32, x: f32) -> f32', 'the angle of the point (x, y) in radians'],
    ['sqrt', 'sqrt(x: f32) -> f32', 'square root'],
    ['exp', 'exp(x: f32) -> f32', 'e to the power x'],
    ['log', 'log(x: f32) -> f32', 'natural logarithm (undefined for zero and below)'],
    ['pow', 'pow(x: f32, y: f32) -> f32', 'x to the power y (undefined for a negative x)'],
    ['abs', 'abs(x: f32) -> f32', 'absolute value (also for whole numbers)'],
    ['min', 'min(a: f32, b: f32) -> f32', 'the smaller of two numbers'],
    ['floor', 'floor(x: f32) -> f32', 'round down'],
    ['dist', 'dist(a: vec3, b: vec3) -> f32', 'the distance between two points (also for vec2)'],
    ['smoothstep', 'smoothstep(a: f32, b: f32, x: f32) -> f32', 'a smooth ramp: 0 below a, 1 above b, an S curve between'],
    ['clamp', 'clamp(x: f32, lo: f32, hi: f32) -> f32', 'x limited to lo..hi'],
    ['max', 'max(a: f32, b: f32) -> f32', 'the larger of two numbers'],
    ['noise', 'noise(x: f32, y: f32) or noise(x, y, z) -> f32', 'smooth value noise 0..1, the same bits on the chip, in the browser and on the processor'],
    ['perlin', 'perlin(x: f32, y: f32) or perlin(x, y, z) -> f32', 'gradient noise 0..1 (random slopes blended), the same everywhere'],
    ['layers', 'layers(n: i64, noise(...)) -> f32', 'adds n (1 to 6) layers of noise or perlin, each twice as fine and half as strong, scaled back to 0..1'],
    ['hash', 'hash(a: i64, b: i64) or hash(a, b, c) -> i64', 'a repeatable whole number 0..65,535 from the inputs (sparkles, random choices)'],
    ['hills', 'hills(seed: i64, size: i64, x: i64, z: i64) -> i64', 'value noise on whole block places with a lattice of 2^size blocks, 0..65,535; the same land a shader draws can be made in tick'],
    ['hills3', 'hills3(seed: i64, size: i64, x: i64, y: i64, z: i64) -> i64', 'the same in three dimensions, 0..65,535'],
    ['bits', 'bits(m: i64) -> i64', 'how many of the low 32 bits of m are set'],
    ['low_bit', 'low_bit(m: i64) -> i64', 'the index of the lowest set bit of m, or -1 when there is none'],
    ['walk', 'walk(vox, from: vec3, dir: vec3, reach: f32) -> Hit', 'the first block along dir (one long: normalize it) as a Hit: id (0 for none), x y z, far, side, u v, at, out'],
    ['vox_see', 'vox_see(x: f32, y: f32, reach: f32) -> Hit', 'the first block this pixel sees, walked by the console in a pass of its own before your colours; keep it to one or two shade calls a picture'],
    ['vox_behind', 'vox_behind(x: f32, y: f32, reach: f32) -> Hit', 'vox_see through glass (shape 33), bent in the first pane near by; ice (34) ends the look at its face; the Hit fields panes and pane say how many and the first one'],
    ['vox_paint', 'vox_paint(h: Hit) -> i64', 'the colour 0..15 of the block picture at the hit; call it before the next walk'],
    ['vox_skin', 'vox_skin(h: Hit, calm: f32) -> i64', 'the block picture at every distance as one number: s & 15 is the colour, bits 4..7 its light (see vox_skin_light), s >> 8 a soft noise of the place'],
    ['vox_skin_light', 'vox_skin_light(s: i64) -> f32', 'the light 0.5..1.875 of a vox_skin number; multiply your brightness by it'],
    ['vox_kind', 'vox_kind(h: Hit) -> i64', 'what the block at the hit is: its flags 1 liquid, 2 glowing, 4 holes, 8 no target, and 16 a cross, 32 loose stuff, 64 a shape of boxes, 128 only its glowing colours glow'],
    ['vox_glow', 'vox_glow(h: Hit) -> f32', 'the light of the world at the hit, 0..1'],
    ['vox_glow_sky', 'vox_glow_sky(h: Hit) -> f32', 'the sky light at the hit, 0..1'],
    ['vox_glow_lamp', 'vox_glow_lamp(h: Hit) -> f32', 'the lamp light at the hit, 0..1'],
    ['vox_light3', 'vox_light3(h: Hit, soft1: i64, soft2: i64) -> vec3', 'x sky light, y lamp light, z corner shade 0..1; liquid and the two block ids soft1, soft2 cast no shade'],
    ['vox_clear', 'vox_clear(p: vec3, d: vec3, reach: f32) -> f32', '1.0 when nothing stands between p and reach blocks along the climbing ray d (the sun), else 0.0; call it after the pixel walk'],
    ['vox_sunlit', 'vox_sunlit(h: Hit) -> f32', '1 in the sun, 0 in shadow, soft between; needs vox_sun(x, y, z) called every tick'],
    ['vox_ray', 'vox_ray(x: f32, y: f32) -> vec3', 'the direction (one long) of this pixel from the camera of vox_cam and vox_look'],
    ['vox_pos', 'vox_pos() -> vec3', 'the eye of the block-world camera'],
    ['vox_dist', 'vox_dist() -> f32', 'the view distance of the block-world camera'],
    ['vox_eye', 'vox_eye() -> View', 'the camera of vox_cam, vox_look and vox_sky as a View'],
    ['vox_depth', 'vox_depth(h: Hit) -> f32', 'how far the hit is along the look axis (what vox_spr measures); give every land pixel a deep()'],
    ['deep', 'deep(colour: i64, brightness: i64, d: f32) -> i64', 'lit() with a distance, so sprites drawn after the shader are hidden where the land is nearer'],
    ['vox_run', 'vox_run(h: Hit) -> i64', 'the running liquid in the hit cell: the height in eighths (1..8) | the way it runs << 4 (0 none, 1..8 in eighths of a turn from +z); 0 where nothing runs'],
    ['vox_top', 'vox_top(x: i64, z: i64) -> i64', 'the y of the highest block of the column (x, z), -1 for none or outside the world; also in tick'],
    ['vox_home', 'vox_home(i: i64) -> i64', 'in an endless world: the low 32 bits of the window corner, i 0 for x, 1 for z; the true place of a hit is h.x + vox_home(0)']
  ];
  const SHADER_ANNS = [
    ['@shader', 'fn name(x: f32, y: f32) -> i64', 'the function runs for every pixel of a shade() call; return lit(colour, brightness)'],
    ['@grid', '@grid(w, h, d) global name: u8[w * h * d];', 'a global array read as name[x, y, z] (a shader reads it from a GPU texture; outside the grid reads give 0)']
  ];

  const NATIVE_BY_NAME = {};
  NATIVES.forEach(function (n) { NATIVE_BY_NAME[n[0]] = n; });

  // ---- hints ---------------------------------------------------------------------------------
  function lev(a, b) {
    const m = a.length, n = b.length;
    if (Math.abs(m - n) > 2) return 99;
    let prev = [], cur = [];
    for (let j = 0; j <= n; j++) prev[j] = j;
    for (let i = 1; i <= m; i++) {
      cur = [i];
      for (let j = 1; j <= n; j++) {
        cur[j] = Math.min(prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] === b[j - 1] ? 0 : 1));
      }
      prev = cur;
    }
    return prev[n];
  }

  function hintFor(msg, cartFnNames) {
    msg = String(msg || '');
    let m;
    // the compiler now says what to write (did you mean ..., write `x as T`): do not say it twice, or differently
    if (/; did you mean '/.test(msg) || /; write `/.test(msg) || /; an? (integer|bool|float)/.test(msg)) return null;
    if (/missing native 'string_/.test(msg)) {
      return 'There are no strings or f-strings on this console: draw numbers with `cursor(x, y); num(v)` or `numz(v, digits)`.';
    }
    if ((m = /unknown function '(\w+)'/.exec(msg))) {
      const want = m[1].toLowerCase();
      const names = NATIVES.map(function (n) { return n[0]; }).concat(SHADER_FNS.map(function (n) { return n[0]; }), cartFnNames || []);
      let best = null, bestD = 3;
      for (let i = 0; i < names.length; i++) {
        const d = lev(want, names[i].toLowerCase());
        if (d < bestD) { bestD = d; best = names[i]; }
      }
      return best ? 'Did you mean `' + best + '`?' : 'See Console API.';
    }
    if (/this shader may take/.test(msg)) return 'Fewer loop turns or fewer texture reads in the shader: the cost adds up for every pixel. Use fewer steps in a ray walk.';
    if (/`shade` needs the name/.test(msg)) return 'Mark the function `@shader` and give shade() its name: `shade(plasma);`.';
    if (/an index with commas/.test(msg)) return 'Mark the array `@grid(w, h, d)` and give the game an `@shader`: `a[x, y, z]` reads a grid.';
    if (/expects (\d+) arg/.test(msg)) {
      const q = /'(\w+)'/.exec(msg);
      if (q && NATIVE_BY_NAME[q[1]]) return NATIVE_BY_NAME[q[1]][1] + ': ' + NATIVE_BY_NAME[q[1]][2];
      return null;
    }
    if (/suffix/.test(msg)) return 'Write `5 as u8`, not `5u8`.';
    if (/cast from 'bool'/.test(msg)) return 'Use `b ? 1 : 0`.';
    if (/must be an array literal/.test(msg)) return 'Pass the raw string straight to `sprite(...)` inside a function.';
    if (/cannot be called by the host/.test(msg)) {
      return '`@entry`, `@on_tick` and `@on_reload` take no parameters and return nothing, an integer or a bool.';
    }
    if (/coroutines are not available/.test(msg)) {
      return '`yield` needs coroutines, which the console does not have: keep state in globals and advance it each tick.';
    }
    if (/`(new|delete)` is not available/.test(msg)) {
      return 'A game has no heap: declare `global pool: Node[64];` and hand out indexes, with a `used` flag per slot.';
    }
    if (/same-type operands/.test(msg)) return 'Cast one side with `as`; integer literals are i64.';
    if (/budget exceeded/.test(msg)) return 'This frame ran more than 2,000,000 steps: an endless loop, or too much drawing?';
    if (/stack overflow/.test(msg)) return 'Recursion deeper than 256 calls.';
    if (/bounds/.test(msg)) return 'An array index was outside the array.';
    if (/division by zero/.test(msg)) return 'Divided by zero.';
    if (/division overflow/.test(msg)) return 'MIN / -1 does not fit the type.';
    if (/integer overflow/.test(msg)) return 'A signed result did not fit its type (debug build).';
    if (/out of memory/.test(msg)) return 'The script used more memory than its limit.';
    if (/assertion failed/.test(msg)) return 'An assert(...) in the game saw a false condition: the text after the colon (if any) says what must hold.';
    if (/missing return/.test(msg)) return 'A function with a result reached its end without `return`: end every path with `return value;` (the name in the message is the function).';
    return null;
  }

  // ---- what a tick costs in milliseconds (the IDE's unit meter) ---------------------------------------------------
  // The same constants as console/core/ember_console.hpp (kHandheldNsPerUnit, kBrowserNsPerUnit, kFrameMs); a test keeps
  // the two in step. The handheld rate is the ANS13's JIT (2026-12-22), the browser rate the interpreter the web runs.
  const NS_HANDHELD = 5.4, NS_BROWSER = 22, NS_BROWSER_WASM = 1.3, FRAME_MS = 1000 / 60;   // NS_BROWSER_WASM: the cart runs as WebAssembly (kBrowserCompiledNsPerUnit)
  function p99Of(list) {              // the 99th percentile of a list of numbers (0 for an empty list)
    if (!list.length) return 0;
    const v = list.slice().sort(function (a, b) { return a - b; });
    return v[Math.min(v.length - 1, Math.floor(0.99 * v.length))];
  }
  // costOf(units): about how many ms a tick of that many units takes on the handheld and in the browser, and which of the
  // two is over a frame ('', 'handheld', 'browser' or 'both')
  function costOf(units, compiled) {
    const hand = units * NS_HANDHELD / 1e6, web = units * (compiled ? NS_BROWSER_WASM : NS_BROWSER) / 1e6;
    const h = hand > FRAME_MS, w = web > FRAME_MS;
    return { handheldMs: hand, browserMs: web, over: h && w ? 'both' : h ? 'handheld' : w ? 'browser' : '' };
  }
  function ms1(x) { return x < 10 ? x.toFixed(1) : String(Math.round(x)); }
  // perfText(unitsList): the meter's second half, e.g. "p99 1.9 ms handheld, 7.4 ms web", with a "!" on a figure over a frame
  function perfText(unitsList, compiled) {
    const c = costOf(p99Of(unitsList), !!compiled);
    return { text: 'p99 ' + ms1(c.handheldMs) + ' ms handheld' + (c.handheldMs > FRAME_MS ? '!' : '') + ', ' +
                   ms1(c.browserMs) + ' ms web' + (c.browserMs > FRAME_MS ? '!' : ''), over: c.over };
  }

  function fnNames(src) {
    const out = [], re = /\bfn\s+([A-Za-z_]\w*)/g;
    let m;
    while ((m = re.exec(src))) out.push(m[1]);
    return out;
  }

  // ---- highlighting: EP.Lex (ide_lex.js) does the tokenizing; this file only patches the DOM (spec 4.E.5) ----------
  function highlight(text) {          // full html for a text (kept for callers and tests; doc code blocks use EP.Lex too)
    return EP.Lex.lexBlock(text) + '\n';
  }

  // ---- byte column -> UTF-16 index ----------------------------------------------------------------
  function byteColToIndex(line, col) {
    let bytes = 0, i = 0;
    const target = Math.max(0, col - 1);
    while (i < line.length && bytes < target) {
      const cp = line.codePointAt(i);
      bytes += cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
      i += cp > 0xffff ? 2 : 1;
    }
    return i;
  }
  function visualCol(line, idx) {
    let v = 0;
    for (let i = 0; i < idx && i < line.length; i++) {
      if (line[i] === '\t') v += 4 - (v % 4); else v++;
    }
    return v;
  }

  // ---- the editor ---------------------------------------------------------------------------------
  function create(root, cb) {
    cb = cb || {};
    root.textContent = '';
    root.classList.add('ed');
    const gutter = document.createElement('div'); gutter.className = 'ed-gutter';
    const gIn = document.createElement('div'); gIn.className = 'ed-gutter-in';
    const gNums = document.createElement('pre'); gNums.className = 'ed-nums'; gNums.setAttribute('aria-hidden', 'true');
    const gMarks = document.createElement('div'); gMarks.className = 'ed-gmarks';
    gIn.appendChild(gNums); gIn.appendChild(gMarks); gutter.appendChild(gIn);
    const view = document.createElement('div'); view.className = 'ed-view';
    const pre = document.createElement('pre'); pre.className = 'ed-hl'; pre.setAttribute('aria-hidden', 'true');
    const marks = document.createElement('div'); marks.className = 'ed-marks';
    const layer = document.createElement('div'); layer.className = 'ed-marks ed-xlayer';   // for the parts (bracket boxes); renderMarks never clears it
    const ta = document.createElement('textarea'); ta.className = 'ed-in';
    ta.setAttribute('aria-label', 'Code of the game');
    ta.setAttribute('aria-describedby', 'edHint');
    ta.spellcheck = false;
    ta.setAttribute('autocapitalize', 'off');
    ta.setAttribute('autocomplete', 'off');
    ta.setAttribute('autocorrect', 'off');
    ta.setAttribute('wrap', 'off');
    view.appendChild(pre); view.appendChild(marks); view.appendChild(layer); view.appendChild(ta);
    root.appendChild(gutter); root.appendChild(view);

    let errors = [];          // [{line, col, idx, msg}]
    let errIdx = 0;
    let trap = null;          // { line, msg }
    let lineCount = 0;
    const self = { lastHighlightMs: 0 };

    let styM = null;     // cached computed metrics; cleared on resize (the font size changes below 600 px) and when fonts load
    function sty() {
      if (!styM) { const c = getComputedStyle(ta); styM = { lh: parseFloat(c.lineHeight) || 20, pt: parseFloat(c.paddingTop) || 0, pl: parseFloat(c.paddingLeft) || 0 }; }
      return styM;
    }
    window.addEventListener('resize', function () { styM = null; });
    if (document.fonts && document.fonts.ready) document.fonts.ready.then(function () { styM = null; });
    function lineH() { return sty().lh; }
    function padTop() { return sty().pt; }
    function padLeft() { return sty().pl; }

    // Block lines (spec 4.E.5): one <span class="ln"> per line (display: block), holding that line's html plus its newline.
    // EP.Lex.Highlighter re-lexes only the lines an edit can affect and reports the changed range; the patcher compares the
    // html of that range against what the DOM already shows and rewrites only the spans whose html changed (a restart from
    // a far opener returns many unchanged lines).
    const hl = new EP.Lex.Highlighter();
    let cache = [];            // the html string each span currently shows
    let version = 0;           // incremented on every text change (cache key for later index and search layers)
    let dirty = false;         // text changed since the last highlight
    let lexMs = 0, domMs = 0;
    function newLine(html) {
      const sp = document.createElement('span'); sp.className = 'ln';
      sp.innerHTML = html + '\n';   // innerHTML: escaped lexer output
      return sp;
    }
    function rehighlight() {
      dirty = false;
      const t0 = performance.now();
      const r = hl.update(ta.value);
      const t1 = performance.now();
      lexMs = t1 - t0;
      if (r.to !== r.from || r.oldTo !== r.from) {
        const html = hl.html;
        let a = r.from, bo = r.oldTo, bn = r.to;
        while (a < bo && a < bn && cache[a] === html[a]) a++;
        while (bo > a && bn > a && cache[bo - 1] === html[bn - 1]) { bo--; bn--; }
        if (a !== bo || a !== bn) {
          const kids = pre.children;
          // sibling walk: kids[a] on a live HTMLCollection is O(children), so removing by index is quadratic
          for (let nd = kids[a], k = bo - a; k > 0; k--) { const nx = nd.nextElementSibling; pre.removeChild(nd); nd = nx; }
          const ref = a < kids.length ? kids[a] : null;
          const frag = document.createDocumentFragment();
          for (let i = a; i < bn; i++) frag.appendChild(newLine(html[i]));
          pre.insertBefore(frag, ref);
          cache = cache.slice(0, a).concat(html.slice(a, bn), cache.slice(bo));
        }
      }
      const n = hl.lines.length;
      if (n !== lineCount) {
        lineCount = n;
        let s = '';
        for (let i = 1; i <= n; i++) s += i + '\n';
        gNums.textContent = s;
        gutter.style.setProperty('--ed-digits', String(Math.max(3, String(n).length)));
      }
      domMs = performance.now() - t1;
      self.lastHighlightMs = lexMs + domMs;
    }

    function syncScroll(nx, ny) {
      const x = nx === undefined ? ta.scrollLeft : nx, y = ny === undefined ? ta.scrollTop : ny;
      const t = 'translate(' + (-x) + 'px,' + (-y) + 'px)';
      pre.style.transform = t;
      marks.style.transform = t;
      layer.style.transform = t;
      gIn.style.transform = 'translateY(' + (-y) + 'px)';
      if (bubble) bubble.style.left = (x + 8) + 'px';
    }

    function caretLine() {
      const v = ta.value, p = ta.selectionStart;
      let c = 1;
      for (let i = 0; i < p; i++) if (v.charCodeAt(i) === 10) c++;
      return c;
    }

    // ---- diagnostics display ----
    let bubble = null;
    function clearMarks() {
      marks.textContent = ''; gMarks.textContent = ''; bubble = null;
    }
    function mk(cls, parent) {
      const d = document.createElement('div'); d.className = cls; parent.appendChild(d); return d;
    }

    const MAX_MARKED_ERRORS = 200;
    function renderMarks() {
      clearMarks();
      const lh = lineH(), pt = padTop(), pl = padLeft();
      const lines = ta.value.split('\n');
      const seen = new Set();
      errors.forEach(function (e, k) {
        if (k >= MAX_MARKED_ERRORS || seen.has(e.line)) return;
        seen.add(e.line);
        const tint = mk('ed-tint', marks); tint.style.top = (pt + (e.line - 1) * lh) + 'px'; tint.style.height = lh + 'px';
        const dot = mk('ed-dot', gMarks); dot.style.top = (pt + (e.line - 1) * lh + lh / 2 - 4) + 'px';
        dot.title = 'line ' + e.line + ': ' + e.msg;                      // E2: a name, and a click that selects this error and jumps to it
        dot.ariaLabel = 'Error on line ' + e.line + ': ' + e.msg;
        dot.setAttribute('role', 'button');
        dot.tabIndex = 0;
        const goErr = function () { errIdx = k; renderBubble(); self.jumpTo(e.line, e.col); };
        dot.addEventListener('click', goErr);
        dot.addEventListener('keydown', function (ev) { if (ev.key === 'Enter' || ev.key === ' ') { ev.preventDefault(); goErr(); } });
        const text = lines[e.line - 1] || '';
        let a = byteColToIndex(text, e.col), b = a;
        if (e.col > 0) {
          const m = /^\w+/.exec(text.slice(a));
          b = m ? a + m[0].length : Math.min(text.length, a + 1);
          if (b === a) b = Math.min(text.length, a + 1);
          if (b > a) {
            const sq = document.createElement('span'); sq.className = 'ed-squiggle';
            sq.textContent = text.slice(a, b).replace(/\t/g, ' ');
            sq.style.top = (pt + (e.line - 1) * lh) + 'px';
            sq.style.left = 'calc(' + pl + 'px + ' + visualCol(text, a) + 'ch)';
            sq.style.height = lh + 'px';
            marks.appendChild(sq);
          }
        }
      });
      if (trap && trap.line > 0) {
        const tint = mk('ed-tint ed-tint-trap', marks);
        tint.style.top = (pt + (trap.line - 1) * lh) + 'px'; tint.style.height = lh + 'px';
        const tri = mk('ed-tri', gMarks); tri.style.top = (pt + (trap.line - 1) * lh + lh / 2 - 5) + 'px';
        tri.title = 'TRAP: ' + trap.msg; tri.ariaLabel = 'Trap on line ' + trap.line + ': ' + trap.msg; tri.setAttribute('role', 'button');
        const tl = trap.line;
        tri.tabIndex = 0;
        const goTrap = function () { if (!errors.length) errIdx = 0; renderBubble(); self.jumpTo(tl, 0); };
        tri.addEventListener('click', goTrap);
        tri.addEventListener('keydown', function (ev) { if (ev.key === 'Enter' || ev.key === ' ') { ev.preventDefault(); goTrap(); } });
      }
      renderBubble();
    }

    function bubbleItems() {
      if (errors.length) return errors.map(function (e) { return { line: e.line, col: e.col, msg: e.msg, kind: 'error' }; });
      if (trap && trap.line > 0) return [{ line: trap.line, col: 0, msg: 'TRAP ' + MID + ' ' + trap.msg, kind: 'trap', raw: trap.msg }];
      return [];
    }

    const fnCache = { t: null, v: null };
    let pointed = null;       // a Log link to a second error on a line: the bubble shows that message, not the first one on the line
    function renderBubble() {
      if (bubble && bubble.parentNode) bubble.parentNode.removeChild(bubble);
      bubble = null;
      const items = bubbleItems();
      if (!items.length) return;
      if (errIdx >= items.length) errIdx = 0;
      const it = items[errIdx];
      const lh = lineH(), pt = padTop();
      const b = document.createElement('div'); b.className = 'ed-bubble' + (it.kind === 'trap' ? ' ed-bubble-trap' : '');
      b.setAttribute('role', 'status');
      const head = document.createElement('div'); head.className = 'ed-bubble-head';
      const label = document.createElement('span'); label.className = 'ed-bubble-msg';
      const said = pointed && pointed.k === errIdx && it.kind === 'error' ? pointed : it;
      label.textContent = 'line ' + it.line + (said.col ? ':' + said.col : '') + ' ' + MID + ' ' + said.msg;
      head.appendChild(label);
      if (items.length > 1) {
        const nav = document.createElement('span'); nav.className = 'ed-bubble-nav';
        const prev = document.createElement('button'); prev.type = 'button'; prev.textContent = '\u25c0';
        prev.setAttribute('aria-label', 'Previous error');
        const next = document.createElement('button'); next.type = 'button'; next.textContent = '\u25b6';
        next.setAttribute('aria-label', 'Next error');
        const cnt = document.createElement('span'); cnt.textContent = (errIdx + 1) + '/' + items.length;
        prev.addEventListener('click', function () { pointed = null; errIdx = (errIdx + items.length - 1) % items.length; renderBubble(); self.jumpTo(items[errIdx].line, items[errIdx].col); });
        next.addEventListener('click', function () { pointed = null; errIdx = (errIdx + 1) % items.length; renderBubble(); self.jumpTo(items[errIdx].line, items[errIdx].col); });
        nav.appendChild(prev); nav.appendChild(cnt); nav.appendChild(next);
        head.appendChild(nav);
      }
      b.appendChild(head);
      const cur = ta.value;
      if (fnCache.t !== cur) { fnCache.t = cur; fnCache.v = fnNames(cur); }       // once per text, not once per bubble render
      const h = hintFor(it.kind === 'trap' ? it.raw : it.msg, cb.otherFnNames ? fnCache.v.concat(cb.otherFnNames()) : fnCache.v);
      if (h) { const hd = document.createElement('div'); hd.className = 'ed-bubble-hint'; hd.textContent = h; b.appendChild(hd); }
      marks.appendChild(b);
      bubble = b;
      b.style.left = (ta.scrollLeft + 8) + 'px';
      // above the line when the caret is on it (so it does not cover the text being typed), unless that would put
      // it above the visible area: then below, where it can be seen
      const aboveTop = pt + (it.line - 1) * lh - b.offsetHeight - 2;
      const above = !ext.cardShown && caretLine() === it.line && aboveTop >= ta.scrollTop;   // 2.13.5: never above while the info card shows
      let top = above ? aboveTop : pt + it.line * lh + 2;
      const cbx = ext.cardShown && ext.cardRect ? ext.cardRect() : null;
      if (cbx) {        // the card had no room above its line and sits below it: the bubble goes under the card
        const cy = cbx.y + ta.scrollTop, cb2 = cy + cbx.h;
        if (top < cb2 + 2 && top + b.offsetHeight + 2 > cy) top = cb2 + 2;
      }
      b.style.top = Math.max(0, top) + 'px';
    }

    // ---- the single edit path, history and notification (spec 4.E.3, 4.E.4) ----
    const bufs = new Map();      // buffer key (cart id and file) -> EP.History (page session only)
    let curKey = '';
    let h = EP.History.create('');
    bufs.set(curKey, h);
    let pending = null;          // { start, end, kind } saved at beforeinput for the input that follows
    let composing = false;
    let lastCU = null, lastCR = null;
    let heldCompile = false, heldChange = false, heldKind = 'type', heldExtra = null;
    const handlers = { edit: [], caret: [], scroll: [], blur: [], keydown: [], beforeinput: [], buffer: [] };
    let featEdit = 0, featCaret = 0, frameM = null;   // frameM: the scroll offsets and client size read once per caret frame (parts write after they read)   // ms the parts spent in the last edit and caret emits (stats().featMs)

    // a whole-text change (cart switch, restore, revert) ends any hold without compiling what was held (the page decides)
    function dropHold() { heldCompile = false; heldChange = false; heldExtra = null; }
    function emit(type, ev) {
      const list = handlers[type];
      for (let i = 0; i < list.length; i++) if (list[i].fn(ev) === true) return true;
      return false;
    }
    let regTrace = null;          // while a part attaches: what it registered, so a part that throws can be undone
    function on(type, fn, prio) {
      const list = handlers[type];
      if (!list) throw new Error('unknown editor event ' + type);
      const entry = { fn: fn, prio: prio || 0, seq: list.length };
      if (regTrace) regTrace.push({ list: list, entry: entry });
      list.push(entry);
      list.sort(function (a, b) { return (b.prio - a.prio) || (a.seq - b.seq); });
    }
    function sel() { return { start: ta.selectionStart, end: ta.selectionEnd }; }
    function touch() { version++; dirty = true; }          // the text changed: line starts and the highlight are stale
    function histState(force) {
      const u = h.canUndo(), r = h.canRedo();
      if (force || u !== lastCU || r !== lastCR) { lastCU = u; lastCR = r; if (cb.onHistory) cb.onHistory(u, r); }
    }
    function scheduleHighlight() {
      if (!hlRaf) hlRaf = requestAnimationFrame(function () { hlRaf = 0; rehighlight(); syncScroll(); });
    }
    // after every text change: highlight once per frame, tell the page (unless held), tell the parts
    // extra (undo/redo only): { stepKind, replaced } = the kind of the step crossed and the text it replaced
    // E1 (4.E.7): squiggles, tints, dots, the bubble and the trap triangle move with their lines. d = { at, del, ins } is the
    // edit that just happened; the old line starts are rebuilt from it, and only when a mark exists and a newline moved.
    function followMarks(d) {
      if (!errors.length && !(trap && trap.line > 0)) return;
      if (d.ins.indexOf('\n') < 0 && d.del.indexOf('\n') < 0) return;
      const nv = ta.value;
      if (nv.substr(d.at, d.ins.length) !== d.ins) return;
      const old = nv.slice(0, d.at) + d.del + nv.slice(d.at + d.ins.length), st0 = [0];
      for (let i = old.indexOf('\n'); i >= 0; i = old.indexOf('\n', i + 1)) st0.push(i + 1);
      let changed = false;
      if (errors.length) {
        const ne = EP.Lex.shiftMarks(errors, d, st0);
        if (ne.length !== errors.length || ne.some(function (m, i) { return m.line !== errors[i].line; })) { errors = ne; changed = true; }
      }
      if (trap && trap.line > 0) {
        const nt = EP.Lex.shiftMarks([trap], d, st0);
        if (!nt.length) { trap = null; changed = true; } else if (nt[0].line !== trap.line) { trap = nt[0]; changed = true; }
      }
      if (changed) renderMarks();
    }
    function notify(kind, d, quiet, extra) {
      followMarks(d);
      scheduleHighlight();
      histState(false);
      if (!quiet) {
        if (heldCompile) { heldChange = true; heldKind = kind; heldExtra = extra || null; if (cb.onHeldEdit) cb.onHeldEdit(); }
        else if (cb.onChange) cb.onChange(ta.value, kind, extra);
      }
      if (handlers.edit.length) { const f0 = performance.now(); emit('edit', { at: d.at, del: d.del, ins: d.ins, kind: kind }); featEdit = performance.now() - f0; }
      caretSoon();
    }
    // history catches up with a text the stack has not seen (an IME still composing, or a native undo that slipped through)
    function syncRecord() {
      const v = ta.value;
      if (v === h.text) return false;
      h.record('cmd', v, null, null, performance.now());
      return true;
    }

    function apply(start, end, text, selStart, selEnd, kind) {
      if (ta.readOnly) return;
      root.classList.remove('ed-bubble-on');
      const before = sel();
      if (selStart === undefined) selStart = start + text.length;
      if (selEnd === undefined) selEnd = selStart;
      ta.setRangeText(text, start, end);
      ta.setSelectionRange(selStart, selEnd);
      touch();
      reveal(selEnd);
      if (!h.record(kind || 'cmd', ta.value, before, { start: selStart, end: selEnd }, performance.now())) return;
      notify(kind || 'cmd', h.lastDiff);
    }

    function stepHistory(redo) {
      if (ta.readOnly) return false;
      root.classList.remove('ed-bubble-on');
      syncRecord();
      const s = redo ? h.redo() : h.undo();
      if (!s) return false;
      const put = redo ? s.ins : s.del, gone = redo ? s.del : s.ins;
      const replaced = s.kind === 'restore' ? ta.value : '';
      ta.setRangeText(put, s.at, s.at + (redo ? s.del.length : s.ins.length));
      let a = redo ? s.selAfter : s.selBefore;
      if (!a) a = redo ? { start: s.at + put.length, end: s.at + put.length } : { start: s.at, end: s.at + put.length };
      const n = ta.value.length;
      ta.setSelectionRange(Math.min(a.start, n), Math.min(a.end, n));
      touch();
      reveal(ta.selectionEnd);
      notify(redo ? 'redo' : 'undo', { at: s.at, del: gone, ins: put }, false, s.kind === 'restore' ? { stepKind: 'restore', replaced: replaced } : null);
      return true;
    }

    // a native input (typing, backspace, paste, cut, drop, IME, a native undo that slipped through): diff against h.text
    function recordNative(inputType) {
      const p = pending; pending = null;
      const v = ta.value;
      if (v === h.text) return;
      touch();
      const kind = inputType ? kindOf(inputType) : 'cmd';   // no inputType (an extension, an older engine): an unknown native change
      if (!h.record(kind, v, p ? { start: p.start, end: p.end } : null, sel(), performance.now())) return;
      // a native undo or redo that slipped through is recorded as a cmd step but reported to the page as undo/redo
      notify(inputType === 'historyUndo' ? 'undo' : inputType === 'historyRedo' ? 'redo' : kind, h.lastDiff);
    }
    function kindOf(t) {
      switch (t) {
        case 'insertText': case 'insertCompositionText': return 'type';
        case 'deleteContentBackward': case 'deleteWordBackward': return 'del-back';
        case 'deleteContentForward': case 'deleteWordForward': return 'del-fwd';
        default: return 'cmd';
      }
    }

    // ---- caret geometry and reveal (spec 4.E.3) ----
    let mirror = null, chW = 0;
    function mirrorEl() {
      if (!mirror) { mirror = document.createElement('div'); mirror.className = 'ed-mirror'; mirror.setAttribute('aria-hidden', 'true'); view.appendChild(mirror); }
      return mirror;
    }
    function charW() {
      if (!chW) { const m = mirrorEl(); m.textContent = '0'.repeat(40); chW = m.getBoundingClientRect().width / 40 || 8; m.textContent = ''; }
      return chW;
    }
    window.addEventListener('resize', function () { chW = 0; });                      // the font size changes below 600 px
    if (document.fonts && document.fonts.ready) document.fonts.ready.then(function () { chW = 0; });   // a late web font changes the glyph width
    function lineIndexOf(off) {          // binary search over the cached line starts
      const st = ext.lineStarts();
      let lo = 0, hi = st.length - 1;
      while (lo < hi) { const mid = (lo + hi + 1) >> 1; if (st[mid] <= off) lo = mid; else hi = mid - 1; }
      return lo;
    }
    // x of an offset in content coordinates (not scrolled), measured with a hidden mirror unless the line is plain ASCII
    function caretX(off, ls) {
      const text = ta.value.slice(ls, off);
      if (/^[\x20-\x7e]*$/.test(text)) return padLeft() + text.length * charW();
      const m = mirrorEl(); m.textContent = text;
      return padLeft() + m.getBoundingClientRect().width;
    }
    function caretRect(off) {
      const st = ext.lineStarts(), i = lineIndexOf(off), lh = lineH();
      return { x: caretX(off, st[i]) - (frameM ? frameM.sx : ta.scrollLeft), y: padTop() + i * lh - (frameM ? frameM.sy : ta.scrollTop), h: lh };
    }
    // the offset of the character under a client point, or -1 (outside the view, below the last line or past the end of a line)
    function offAt(clientX, clientY) {
      const r = ta.getBoundingClientRect();
      if (clientX < r.left || clientX >= r.left + ta.clientWidth || clientY < r.top || clientY >= r.top + ta.clientHeight) return -1;
      const st = ext.lineStarts(), lh = lineH();
      const li = Math.floor((clientY - r.top + ta.scrollTop - padTop()) / lh);
      if (li < 0 || li >= st.length) return -1;
      const ls = st[li], le = li + 1 < st.length ? st[li + 1] - 1 : ta.value.length;
      const x = clientX - r.left + ta.scrollLeft - padLeft();
      if (x < 0 || le === ls) return -1;
      const text = ta.value.slice(ls, le);
      if (/^[\x20-\x7e]*$/.test(text)) { const c = Math.floor(x / charW()); return c < text.length ? ls + c : -1; }
      // tabs or non-ASCII: binary search over mirror widths for the last character that starts at or before x
      const m = mirrorEl();
      function wAt(i) { m.textContent = text.slice(0, i); return m.getBoundingClientRect().width; }
      if (x >= wAt(text.length)) return -1;
      let lo = 0, hi = text.length - 1;
      while (lo < hi) { const mid = (lo + hi + 1) >> 1; if (wAt(mid) <= x) lo = mid; else hi = mid - 1; }
      return ls + lo;
    }
    // reveal(off[, end]): scrolls so off is visible; with end (a find match) the whole match too when it is on one line and fits the view
    function reveal(off, end) {
      const cw = ta.clientWidth, ch = ta.clientHeight;
      if (!cw || !ch) return;
      const lh = lineH();
      const sx0 = ta.scrollLeft, sy0 = ta.scrollTop, sh = ta.scrollHeight, sw = ta.scrollWidth;    // every read first, then at most one write each: a read after a write forces a layout of the whole textarea
      let i = 0, ls = 0;                                // the line of off, counted without flushing the highlight
      const tv = ta.value;                              // one read: the getter is slow after undo/redo in Chromium
      for (let k = tv.indexOf('\n'); k >= 0 && k < off; k = tv.indexOf('\n', k + 1)) { i++; ls = k + 1; }
      let b0 = ext.topInset || 0, b1 = ch - (ext.bottomInset || 0);   // the find bar covers the top of the view, the phone strip the bottom
      if (window.visualViewport && window.matchMedia && window.matchMedia('(pointer: coarse)').matches) {
        const r = ta.getBoundingClientRect(), vv = window.visualViewport;
        const t0 = Math.max(b0, vv.offsetTop - r.top), t1 = Math.min(ch, vv.offsetTop + vv.height - r.top - (ext.bottomInset || 0));
        if (t1 - t0 >= lh * 2) { b0 = t0; b1 = t1; }
      }
      const top = padTop() + i * lh, y = top - sy0;
      let ny = sy0, nx = sx0;
      if (y < b0 || y + lh > b1) ny = Math.max(0, top - b0 - (b1 - b0) / 3);
      const col = off - ls;
      if (sx0 !== 0 || padLeft() + col * charW() * 4 >= cw - 24) {       // a short, unscrolled line cannot hide the caret
        const x = caretX(off, ls);
        if (x < sx0 + 8) nx = Math.max(0, x - 48);
        else if (x > sx0 + cw - 24) nx = x - cw + 48;
      }
      if (typeof end === 'number' && end > off) {
        const le = tv.indexOf('\n', off);
        if (le < 0 || le >= end) {                                        // the match sits on one line
          if (sx0 !== 0 || nx !== 0 || padLeft() + (end - ls) * charW() * 4 >= cw - 24) {
            const x0 = caretX(off, ls), x1 = caretX(end, ls);
            if (x1 - x0 <= cw - 72 && x1 > nx + cw - 24) nx = x1 - cw + 48;
          }
        }
      }
      ny = Math.min(ny, Math.max(0, sh - ch)); nx = Math.min(nx, Math.max(0, sw - cw));    // the browser clamps the write: sync to the position the textarea really ends at
      if (ny !== sy0) ta.scrollTop = ny;
      if (nx !== sx0) ta.scrollLeft = nx;
      syncScroll(nx, ny);
    }

    function lineStartOf(p) { return ta.value.lastIndexOf('\n', p - 1) + 1; }
    function lineEndOf(p) { const k = ta.value.indexOf('\n', p); return k < 0 ? ta.value.length : k; }

    function indentSelection(dedent) {
      const v = ta.value;
      let s = ta.selectionStart, e = ta.selectionEnd;
      if (!dedent && s === e) {
        const col = s - lineStartOf(s);
        const pad = 4 - (col % 4);
        apply(s, e, ' '.repeat(pad), undefined, undefined, 'indent');
        return;
      }
      const a = lineStartOf(s);
      let b = e;
      if (e > s && v[e - 1] === '\n') b = e - 1;       // a selection ending right after a newline excludes that line
      const end = lineEndOf(b);
      const block = v.slice(a, end).split('\n');
      let firstDelta = 0, total = 0;
      const out = block.map(function (ln, i) {
        let r = ln, d = 0;
        if (!dedent) { r = '    ' + ln; d = 4; }
        else {
          const m = /^( {1,4}|\t)/.exec(ln);
          if (m) { r = ln.slice(m[0].length); d = -m[0].length; }
        }
        if (i === 0) firstDelta = d;
        total += d;
        return r;
      });
      apply(a, end, out.join('\n'), Math.max(a, s + firstDelta), e + total, 'indent');
    }

    function toggleComment() {
      const v = ta.value;
      const s = ta.selectionStart, e = ta.selectionEnd;
      const a = lineStartOf(s);
      let b = e;
      if (e > s && v[e - 1] === '\n') b = e - 1;
      const end = lineEndOf(b);
      const block = v.slice(a, end).split('\n');
      const all = block.every(function (l) { return l.trim() === '' || /^\s*\/\//.test(l); });
      let delta = 0, firstDelta = 0;
      const out = block.map(function (l, i) {
        let r = l;
        if (l.trim() === '') return l;
        if (all) r = l.replace(/^(\s*)\/\/ ?/, '$1');
        else r = l.replace(/^(\s*)/, '$1// ');
        if (i === 0) firstDelta = r.length - l.length;
        delta += r.length - l.length;
        return r;
      });
      apply(a, end, out.join('\n'), Math.max(a, s + firstDelta), e + delta, 'comment');
    }

    function onKeyDown(ev) {
      if (ev.isComposing) return;
      const mod = ev.ctrlKey || ev.metaKey;
      if (ev.key === 'Escape') { ev.preventDefault(); if (cb.onEscape) cb.onEscape(); return; }
      if (mod && ev.key === 'Enter') {
        ev.preventDefault();
        if (ev.shiftKey) { if (cb.onReset) cb.onReset(); } else if (cb.onCompileNow) cb.onCompileNow();
        return;
      }
      if (mod && !ev.shiftKey && !ev.altKey && (ev.key === 's' || ev.key === 'S')) {
        ev.preventDefault(); if (cb.onCompileNow) cb.onCompileNow(); return;
      }
      if (mod && ev.key === '/') { ev.preventDefault(); toggleComment(); return; }
      if (mod && !ev.altKey && (ev.key === 'z' || ev.key === 'Z')) { ev.preventDefault(); stepHistory(ev.shiftKey); return; }
      if (ev.ctrlKey && !ev.shiftKey && !ev.altKey && !ev.metaKey && (ev.key === 'y' || ev.key === 'Y')) { ev.preventDefault(); stepHistory(true); return; }
      if (mod || ev.altKey) return;
      if (ev.key === 'Tab') { if (ta.readOnly) return; ev.preventDefault(); indentSelection(ev.shiftKey); return; }
      if (ev.key === 'Enter' && !ev.shiftKey) {
        const s = ta.selectionStart, e = ta.selectionEnd;
        const ls = lineStartOf(s);
        const before = ta.value.slice(ls, s);
        const ind = /^[ \t]*/.exec(before)[0];
        const extra = /\{\s*$/.test(before) ? '    ' : '';
        ev.preventDefault();
        apply(s, e, '\n' + ind + extra, undefined, undefined, 'newline');
        return;
      }
      if (ev.key === '}' && ta.selectionStart === ta.selectionEnd) {
        const s = ta.selectionStart, ls = lineStartOf(s);
        const before = ta.value.slice(ls, s);
        if (before.length >= 4 && /^ +$/.test(before) || /^\t$/.test(before)) {
          ev.preventDefault();
          const keep = before.length >= 4 && /^ +$/.test(before) ? before.slice(4) : '';
          apply(ls, s, keep + '}', undefined, undefined, 'dedent');
        }
      }
    }

    ta.addEventListener('keydown', function (ev) {
      if (ev.isComposing) return;
      if (handlers.keydown.length && emit('keydown', ev)) { ev.preventDefault(); return; }
      onKeyDown(ev);
    });
    // Re-highlighting and the scroll sync are coalesced to at most once per animation frame (spec 4.B.8).
    let hlRaf = 0;
    function flushHighlight() {
      if (hlRaf) { cancelAnimationFrame(hlRaf); hlRaf = 0; }
      rehighlight();
      syncScroll();
    }
    // history interception: the Edit menu, the context menu, iOS shake and three-finger undo go to our stack
    on('beforeinput', function (ev) {
      if (ev.inputType !== 'historyUndo' && ev.inputType !== 'historyRedo') return false;
      if (!ev.cancelable) return false;               // not cancelable: the native result arrives as an input and is recorded as a cmd step
      ev.preventDefault();
      stepHistory(ev.inputType === 'historyRedo');
      return true;
    }, 100);
    ta.addEventListener('beforeinput', function (ev) {
      if (handlers.beforeinput.length && emit('beforeinput', ev)) { if (ev.cancelable) ev.preventDefault(); return; }
      if (ev.defaultPrevented) return;
      if (composing && pending) return;               // a composition is one step: keep the selection from its first beforeinput
      pending = { start: ta.selectionStart, end: ta.selectionEnd, kind: kindOf(ev.inputType) };
      // an input follows synchronously; if none does (Backspace at offset 0) the selection must not leak into a later step
      setTimeout(function () { if (!composing) pending = null; }, 0);
    });
    ta.addEventListener('compositionstart', function () { composing = true; pending = { start: ta.selectionStart, end: ta.selectionEnd, kind: 'type' }; });
    ta.addEventListener('compositionend', function () { composing = false; recordNative('insertCompositionText'); });
    ta.addEventListener('input', function (ev) {
      root.classList.remove('ed-bubble-on');
      if (composing || ev.isComposing) {                // live feedback only: the step is recorded at compositionend
        touch(); scheduleHighlight();
        return;                                         // never onChange here: the step and its hold checks come from compositionend
      }
      recordNative(ev.inputType);
    });
    ta.addEventListener('blur', function () { emit('blur', null); });
    let caretRaf = 0;
    function caretSoon() {
      if (!handlers.caret.length || caretRaf) return;
      caretRaf = requestAnimationFrame(function () { caretRaf = 0; if (dirty || hlRaf) flushHighlight(); void ta.scrollHeight; /* the highlight patch and the browser's own layout of the edit are not the parts' cost (featMs) */ frameM = { sx: ta.scrollLeft, sy: ta.scrollTop, cw: ta.clientWidth, ch: ta.clientHeight, oh: ta.offsetHeight }; const f0 = performance.now(); try { emit('caret', sel()); } finally { featCaret = performance.now() - f0; frameM = null; } });
    }
    document.addEventListener('selectionchange', function () { if (document.activeElement === ta) caretSoon(); });
    ta.addEventListener('scroll', function () { syncScroll(); if (handlers.scroll.length) emit('scroll', null); });
    ['keyup', 'click', 'focus'].forEach(function (evn) {
      ta.addEventListener(evn, function () { if (errors.length || trap) renderBubble(); });
    });

    // ---- API ----
    self.getValue = function () { return ta.value; };
    self.composing = function () { return composing; };   // an input method is at work: its text is not final and no step yet
    // setBuffer(key, src, view): show src as buffer key (cart id and file). The buffer's history is reused iff it describes exactly src.
    // view ({ start, end, scrollTop, scrollLeft }, from getView) puts the caret and scroll back; without it both go to the top.
    self.setBuffer = function (key, src, view) {
      if (ta.value !== h.text) h.record('cmd', ta.value, null, null, performance.now());   // never leave a buffer behind its text
      curKey = key;
      h = EP.History.bufferFor(bufs, key, src);
      pending = null; composing = false;
      ta.value = src; touch();
      const n = src.length, v = view || { start: 0, end: 0, scrollTop: 0, scrollLeft: 0 };
      ta.setSelectionRange(Math.min(v.start, n), Math.min(v.end, n));
      errors = []; trap = null; errIdx = 0;
      flushHighlight(); clearMarks();
      dropHold(); emit('buffer', null);
      ta.scrollTop = v.scrollTop; ta.scrollLeft = v.scrollLeft; syncScroll();
      histState(true);
    };
    self.getView = function () { return { start: ta.selectionStart, end: ta.selectionEnd, scrollTop: ta.scrollTop, scrollLeft: ta.scrollLeft }; };
    self.renameBuffer = function (oldKey, newKey) {
      if (oldKey === newKey) return;
      if (oldKey === curKey) { syncRecord(); curKey = newKey; }
      const hist = bufs.get(oldKey);
      if (hist) { bufs.set(newKey, hist); bufs.delete(oldKey); }
    };
    self.setValue = function (src) { bufs.delete(curKey); self.setBuffer(curKey, src); };
    // replaceAll(src, { notify, kind, keepView }): the whole text as one undoable step; notify: false skips onChange (no compile);
    // keepView leaves the caret and scroll where they were (clamped to the new text); follow: the caret stays at its words when something changed before them
    self.replaceAll = function (src, opts) {
      opts = opts || {};
      if (ta.readOnly) return false;
      syncRecord();
      const before = sel(), old = ta.value;
      if (src === old) return false;
      ta.setRangeText(src, 0, old.length);
      const d = opts.follow ? EP.History.diff(old, src) : null;
      const follow = function (at) { return !d || at <= d.at ? at : at >= d.at + d.del.length ? at + d.ins.length - d.del.length : d.at + Math.min(at - d.at, d.ins.length); };
      const after = opts.follow ? { start: follow(before.start), end: follow(before.end) } : opts.keepView ? { start: Math.min(before.start, src.length), end: Math.min(before.end, src.length) } : { start: 0, end: 0 };
      ta.setSelectionRange(after.start, after.end);
      touch();
      errors = []; trap = null; errIdx = 0; clearMarks();
      if (!opts.keepView && !opts.follow) { ta.scrollTop = 0; ta.scrollLeft = 0; }
      const kind = opts.kind || 'replace';
      if (!h.record(kind, ta.value, before, after, performance.now())) return false;
      dropHold(); emit('buffer', null);
      notify(kind, h.lastDiff, opts.notify === false);
      flushHighlight();
      return true;
    };
    self.undo = function () { return stepHistory(false); };
    self.redo = function () { return stepHistory(true); };
    self.canUndo = function () { return h.canUndo(); };
    self.canRedo = function () { return h.canRedo(); };
    self.setDiagnostics = function (records) {
      const seen = new Set();
      const lines = ta.value.split('\n');
      const was = errors[errIdx] ? { k: errIdx, msg: errors[errIdx].msg } : null, wasPointed = pointed;
      errors = [];
      (records || []).forEach(function (r) {
        if (!ERROR_KINDS.has(r.kind) || !(r.line > 0) || seen.has(r.line)) return;
        seen.add(r.line);
        errors.push({ line: r.line, col: r.col, idx: byteColToIndex(lines[r.line - 1] || '', r.col), msg: r.msg });
      });
      errors.sort(function (a, b) { return a.line - b.line; });
      // A compile that ends after the caret was put on an error (a Log link, Next, the dot) must not take the bubble back to the first one: the
      // bubble stays with the error the caret is on, and with the message a Log link pointed at when that error is the same.
      errIdx = 0; pointed = null;
      const here = caretLine();
      for (let k = 0; k < errors.length; k++) if (errors[k].line === here) { errIdx = k; break; }
      if (was && wasPointed && wasPointed.k === was.k && errIdx === was.k && errors[errIdx].msg === was.msg) pointed = wasPointed;
      renderMarks();
    };
    self.jumpToError = function (k, said) {
      const e = errors[k];
      if (!e) return;
      pointed = said && said.msg && said.msg !== e.msg ? { k: k, msg: said.msg, col: said.col } : null;
      errIdx = k; self.jumpTo(e.line, said && said.msg ? said.col : e.col); renderBubble();
    };
    self.errorOn = function (line) { for (let k = 0; k < errors.length; k++) if (errors[k].line === line) return k; return -1; };
    self.firstError = function () { return errors.length ? { line: errors[0].line, col: errors[0].col, msg: errors[0].msg } : null; };
    self.revealCaret = function () { reveal(ta.selectionStart); };
    self.setTrap = function (line, msg) { trap = { line: line | 0, msg: String(msg || '') }; renderMarks(); };
    self.clearTrap = function () { if (trap) { trap = null; renderMarks(); } };
    self.focus = function () { ta.focus(); };
    self.setReadOnly = function (b, reason) { ta.readOnly = !!b; if (b && reason) ta.dataset.readOnlyReason = reason; else delete ta.dataset.readOnlyReason; };
    self.jumpTo = function (line, col) {
      const lines = ta.value.split('\n');
      line = Math.max(1, Math.min(lines.length, line | 0));
      let off = 0;
      for (let i = 0; i < line - 1; i++) off += lines[i].length + 1;
      off += col > 0 ? byteColToIndex(lines[line - 1], col) : 0;
      ta.focus();
      if (errors.some(function (e) { return e.line === line; }) || (trap && trap.line === line)) root.classList.add('ed-bubble-on');
      ta.setSelectionRange(off, off);
      const lh = lineH();
      const want = (line - 1) * lh - ta.clientHeight / 3;
      ta.scrollTop = Math.max(0, want);
      syncScroll();
    };
    self.insertAtCaret = function (text) {
      ta.focus({ preventScroll: true });
      apply(ta.selectionStart, ta.selectionEnd, text, undefined, undefined, 'swatch');
    };
    self.hasText = function () { return ta.value.length > 0; };
    self.selectAll = function () { ta.focus(); ta.select(); };
    self.refresh = function () { renderMarks(); syncScroll(); };
    self.textarea = ta;
    // The 2.13.3 ext object the ide_* parts use (EC adds offAt and EP.IDE.attach).
    const ext = {
      ta: ta, view: view, marks: marks, lex: hl,
      get version() { return version; },
      apply: apply, reveal: reveal, caretRect: caretRect, offAt: offAt, on: on,
      // IDE.attach brackets each part with traceBegin/traceEnd(false) (keep) or traceEnd(true) (undo what the part registered)
      traceBegin: function () {
        regTrace = [];
        const targets = [ta, view, window, document], saved = [];
        targets.forEach(function (t) {
          const add = t.addEventListener;
          t.addEventListener = function (ty, f, o) { regTrace.push({ target: t, type: ty, fn: f, opts: o }); return add.call(t, ty, f, o); };
        });
        const roots = [view, layer, document.body].filter(Boolean);
        roots.forEach(function (r) { saved.push(new Set(Array.prototype.slice.call(r.children))); });
        regTrace.restore = function () { targets.forEach(function (t) { delete t.addEventListener; }); };
        regTrace.added = function () {                 // nodes a part appended to the view, the layer or the body
          const out = [];
          roots.forEach(function (r, i) { Array.prototype.forEach.call(r.children, function (c) { if (!saved[i].has(c)) out.push(c); }); });
          return out;
        };
      },
      traceEnd: function (undo) {
        const tr = regTrace; regTrace = null;
        if (!tr) return;
        tr.restore();
        if (!undo) return;
        tr.forEach(function (r) {
          if (r.list) { const i = r.list.indexOf(r.entry); if (i >= 0) r.list.splice(i, 1); }
          else (r.target || ta).removeEventListener(r.type, r.fn, r.opts);
        });
        tr.added().forEach(function (n) { if (n.parentNode) n.parentNode.removeChild(n); });
      },
      layer: layer,                                    // a second marks layer for the parts (bracket boxes); scrolls with the text
      cardRect: null,                                  // () -> {y, h} of the card in view coordinates (set by the assist part)
      // oh: the view's height (the client height loses a classic horizontal scrollbar)
      metrics: function () { return frameM || { sx: ta.scrollLeft, sy: ta.scrollTop, cw: ta.clientWidth, ch: ta.clientHeight, oh: ta.offsetHeight }; },
      navigated: function (fromLine, toLine, label, fromPath, toPath) { if (cb.onNavigate) cb.onNavigate(fromLine, toLine, label, fromPath, toPath); },   // after a jump (F5): the page's status Back link
      cardShown: false,                                // set by the assist part while the signature or info card shows (2.13.5)
      rebubble: function () { if (bubble) renderBubble(); },   // re-place the error bubble after cardShown changed
      undo: function () { return stepHistory(false); }, redo: function () { return stepHistory(true); },
      canUndo: function () { return h.canUndo(); }, canRedo: function () { return h.canRedo(); },
      // the top undo (or redo) step as { kind, at, delLen, insLen }, or null; also null while the textarea is ahead of the history
      peek: function (redo) { return ta.value === h.text ? h.peek(!!redo) : null; },
      indent: indentSelection,                         // Tab / Shift+Tab from the phone strip
      topInset: 0,                                     // the find bar's height while it is open (EE); reveal keeps the caret line below it
      bottomInset: 0,                                  // the phone strip's height (EC); reveal keeps the caret line above it
      lineStarts: function () { if (dirty || hlRaf) flushHighlight(); return hl.starts(); },
      flush: function () { if (dirty || hlRaf) flushHighlight(); },
      // the names of the cart's colours changed (EP.Lex.setPaletteSlots said so): every line is lexed again
      relex: function () { hl.invalidate(); touch(); scheduleHighlight(); },
      holdCompile: function (on) {
        on = !!on;
        if (on === heldCompile) return;
        heldCompile = on;
        if (on && cb.onHold) cb.onHold();                // the page cancels a compile it has already scheduled
        if (!on && heldChange) { heldChange = false; const ex = heldExtra; heldExtra = null; if (cb.onChange) cb.onChange(ta.value, heldKind, ex); }
      }
    };
    self.ext = ext;
    self.stats = function () { return { lexMs: lexMs, domMs: domMs, featMs: featEdit + featCaret, lines: hl.lines.length, steps: h.steps() }; };

    rehighlight();
    return self;
  }

  // EP.IDE: the feature-part registry (2.13.2). attach() calls every part in registration order inside try/catch.
  const IDE = {
    parts: [],
    register: function (part) { IDE.parts.push(part); },
    attach: function (editor, opts) {
      opts = opts || {};
      IDE.parts.forEach(function (part) {
        const ex = editor.ext;
        if (ex.traceBegin) ex.traceBegin();
        try { part.attach(ex, opts); if (ex.traceEnd) ex.traceEnd(false); }
        catch (e) { if (ex.traceEnd) ex.traceEnd(true); if (opts.log) opts.log('editor feature ' + part.name + ' is off: ' + String((e && e.message) || e)); }
      });
    }
  };
  EP.IDE = IDE;

  EP.Editor = { create: create, hintFor: hintFor, tickCost: { NS_HANDHELD: NS_HANDHELD, NS_BROWSER: NS_BROWSER, NS_BROWSER_WASM: NS_BROWSER_WASM, FRAME_MS: FRAME_MS, p99Of: p99Of, costOf: costOf, perfText: perfText }, NATIVES: NATIVES, SHADER_FNS: SHADER_FNS, SHADER_ANNS: SHADER_ANNS, MATH: MATH, ERROR_KINDS: ERROR_KINDS, highlight: highlight, esc: EP.Lex.esc };
})();

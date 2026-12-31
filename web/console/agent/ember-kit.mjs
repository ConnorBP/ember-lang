#!/usr/bin/env node
// ember-kit.mjs - make, run and test games for the Ember Pocket from a coding agent, with nothing but the website.
//
// One file, Node 18 or newer, no packages. It takes everything else from the site it came from (the engine, the page's own
// code for bundling, sharing and help, the skills for your agent) through agent/manifest.json, checks each file against the
// SHA-256 listed there and keeps it in a cache, so it also works offline after the first run.
//
//   node ember-kit.mjs init [DIR]                set up a project (game, test, skills, agent settings)
//   node ember-kit.mjs check FILE|DIR            compile; each problem as file:line:col message
//   node ember-kit.mjs play FILE|DIR --keys "right 30, a 2" --shots 0,60 --sheet sheet.png
//   node ember-kit.mjs test [FILES]              run tests/*.test.mjs
//   node ember-kit.mjs soak FILE|DIR             many repeatable random players
//   node ember-kit.mjs docs [WORDS]              search the guide and the natives
//   node ember-kit.mjs link FILE|DIR             the address that opens the game in the web app
//   node ember-kit.mjs mcp                       the same tools as an MCP server on stdio
//   node ember-kit.mjs update | version | help
//
// Exit codes: 0 good, 1 the game failed (compile error, fault, failed test, soak finding), 2 wrong use. --json for machines.
// Games run inside the WebAssembly engine: no file, network or process access. This kit never sends your files anywhere;
// it only downloads from the site (and says what it downloads). ASCII only.
import fs from 'node:fs';
import path from 'node:path';
import os from 'node:os';
import zlib from 'node:zlib';
import vm from 'node:vm';
import crypto from 'node:crypto';
import { createRequire } from 'node:module';
import { fileURLToPath, pathToFileURL } from 'node:url';

export const KIT_VERSION = '1.0.0';
const DEFAULT_SITE = 'https://ember.segfault.site/';
const MANIFEST_FORMAT = 'ember-agent-kit';
const SELF = fileURLToPath(import.meta.url);

// ---------------------------------------------------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------------------------------------------------

/** A problem the person (or agent) can fix: wrong use (code 2), a missing network or file. Not a bug of the kit. */
export class KitError extends Error {
  constructor(message, code = 2) { super(message); this.name = 'KitError'; this.code = code; }
}

const sha256 = (buf) => crypto.createHash('sha256').update(buf).digest('hex');
const enc = new TextEncoder();
const dec = new TextDecoder();
const plural = (n, one, many = one + 's') => n + ' ' + (n === 1 ? one : many);
const fmtPct = (x) => (x >= 10 ? x.toFixed(0) : x >= 1 ? x.toFixed(1) : x.toFixed(2)) + '%';
const fmtInt = (n) => String(Math.round(n)).replace(/\B(?=(\d{3})+(?!\d))/g, ',');

function writeFileAtomic(file, data) {
  fs.mkdirSync(path.dirname(file), { recursive: true });
  const tmp = file + '.' + process.pid + '.tmp';
  fs.writeFileSync(tmp, data);
  fs.renameSync(tmp, file);
}

// ---------------------------------------------------------------------------------------------------------------------
// The site, the manifest and the cache
// ---------------------------------------------------------------------------------------------------------------------

function cacheRoot() {
  if (process.env.EMBER_KIT_CACHE) return path.resolve(process.env.EMBER_KIT_CACHE);
  if (process.platform === 'win32' && process.env.LOCALAPPDATA) return path.join(process.env.LOCALAPPDATA, 'ember-kit');
  const base = process.env.XDG_CACHE_HOME || path.join(os.homedir(), '.cache');
  return path.join(base, 'ember-kit');
}

/**
 * A site: where files come from. file(rel) gives a path in the cache of a file whose SHA-256 is the one the manifest lists.
 * Nothing unchecked is ever used. A site that answers 200 with its start page for a missing path is caught the same way: the
 * bytes do not match.
 */
export class Site {
  constructor(base, { offline = false, say = () => {} } = {}) {
    let u;
    try { u = new URL(base); } catch { throw new KitError('The site address "' + base + '" is not a web address (try https://ember.segfault.site/).'); }
    if (u.protocol !== 'http:' && u.protocol !== 'https:') throw new KitError('The site address must start with http:// or https://');
    u.hash = ''; u.search = '';
    if (!u.pathname.endsWith('/')) u.pathname += '/';
    this.base = u.toString();
    this.offline = offline;
    this.say = say;
    this.dir = path.join(cacheRoot(), (u.host + u.pathname).replace(/[^A-Za-z0-9._-]+/g, '_'));
    this.manifestData = null;
    this.usedCache = false;
  }

  async download(rel, timeoutMs = 30000, quiet = false) {
    const url = new URL(rel, this.base).toString();
    if (!quiet) this.say('downloading ' + url);
    let res;
    try { res = await fetch(url, { signal: AbortSignal.timeout(timeoutMs), redirect: 'follow' }); }
    catch (e) { throw new KitError('Cannot reach ' + url + ' (' + (e && e.cause && e.cause.code || e && e.name || 'network error') + ').', 3); }
    if (!res.ok) throw new KitError(url + ' answered ' + res.status + '.', 3);
    return Buffer.from(await res.arrayBuffer());
  }

  parseManifest(buf) {
    const text = buf.toString('utf8');
    if (/^\s*</.test(text)) throw new KitError('This address answered with a web page, not the kit manifest. Is it the Ember Pocket site, and is it a version that has the agent kit?', 3);
    let m;
    try { m = JSON.parse(text); } catch { throw new KitError('The kit manifest is damaged (not JSON).', 3); }
    if (!m || m.format !== MANIFEST_FORMAT || !m.files || typeof m.files !== 'object') throw new KitError('The kit manifest is not in the expected format.', 3);
    for (const [rel, f] of Object.entries(m.files)) {
      if (!f || !/^[0-9a-f]{64}$/.test(f.sha256) || !(f.bytes >= 0) || rel.startsWith('/') || rel.split('/').includes('..')) throw new KitError('The kit manifest lists a bad entry: ' + rel, 3);
    }
    return m;
  }

  /** The manifest: from the network, else from the cache (said aloud). Kept for the life of this object. */
  async manifest({ refresh = false } = {}) {
    if (this.manifestData && !refresh) return this.manifestData;
    const cached = path.join(this.dir, 'manifest.json');
    let problem = null;
    if (!this.offline) {
      try {
        const buf = await this.download('agent/manifest.json', 15000, true);
        const m = this.parseManifest(buf);
        writeFileAtomic(cached, buf);
        this.manifestData = m;
        return m;
      } catch (e) { if (!(e instanceof KitError)) throw e; problem = e; }
    }
    if (fs.existsSync(cached)) {
      try {
        this.manifestData = this.parseManifest(fs.readFileSync(cached));
        this.usedCache = true;
        this.say((this.offline ? 'offline' : (problem ? problem.message : 'site not reachable')) + ' - using the kit files kept from the last run');
        return this.manifestData;
      } catch { /* a damaged cache copy: fall through to the real problem */ }
    }
    if (problem) throw new KitError(problem.message + ' Nothing is kept from an earlier run, so connect once and run again.', 3);
    throw new KitError('Offline and nothing is kept from an earlier run: connect once and run again.', 3);
  }

  /** The cached path of `rel`, downloaded when missing or when what is kept does not match the manifest. */
  async file(rel) {
    const m = await this.manifest();
    const want = m.files[rel];
    if (!want) throw new KitError('The site does not offer ' + rel + ' (an older or different kit version).', 3);
    const local = path.join(this.dir, ...rel.split('/'));
    const good = (buf) => buf.length === want.bytes && sha256(buf) === want.sha256;
    if (fs.existsSync(local) && good(fs.readFileSync(local))) return local;
    if (this.offline || this.usedCache) throw new KitError('Offline, and ' + rel + ' is not kept (or is damaged). Connect once and run again.', 3);
    const buf = await this.download(rel);
    if (!good(buf)) {
      throw new KitError('The download of ' + rel + ' is damaged or is not the file the manifest lists (' + buf.length + ' bytes, expected ' + want.bytes + '). Nothing was used. Run again; if it stays, the site is being updated.', 3);
    }
    writeFileAtomic(local, buf);
    return local;
  }

  async read(rel) { return fs.readFileSync(await this.file(rel)); }
  async files(prefix) { return Object.keys((await this.manifest()).files).filter((k) => k.startsWith(prefix)); }
}

// ---------------------------------------------------------------------------------------------------------------------
// The page's own code, run here: bundling, share links, hints, cost, help data
// ---------------------------------------------------------------------------------------------------------------------

/** Loads the site's own scripts (they are plain browser scripts) into a small sandbox with a fake `window`. */
export class PageCode {
  constructor(site) { this.site = site; this.ctx = null; this.bundle = null; this.share = null; }

  // cart_bundle.js and cart_share.js export themselves as CommonJS; cart_share.js requires './cart_bundle.js' from its own folder.
  async bundler() {
    if (!this.bundle) {
      const p = await this.site.file('cart_bundle.js');
      await this.site.file('cart_share.js');
      const req = createRequire(p);
      this.bundle = req(p);
    }
    return this.bundle;
  }
  async sharer() {
    await this.bundler();
    if (!this.share) this.share = createRequire(await this.site.file('cart_share.js'))(await this.site.file('cart_share.js'));
    return this.share;
  }
  async editor() {   // EP.Editor: hintFor(), NATIVES, tickCost (the page's own cost figures)
    if (this.ctx && this.ctx.editor) return this.ctx.editor;
    const w = { addEventListener() {}, removeEventListener() {} };
    const ctx = vm.createContext({ window: w, document: {} });
    for (const f of ['ide_lex.js', 'editor.js']) vm.runInContext((await this.site.read(f)).toString('utf8'), ctx, { filename: f });
    this.ctx = { editor: w.EP.Editor, window: w };
    return this.ctx.editor;
  }
  async docs() {   // EP.DOCS: the guide as pages of markdown
    if (this.docsData) return this.docsData;
    const w = {};
    vm.runInNewContext((await this.site.read('ide_docs_data.js')).toString('utf8'), { window: w }, { filename: 'ide_docs_data.js' });
    this.docsData = w.EP.DOCS;
    return this.docsData;
  }
}

// ---------------------------------------------------------------------------------------------------------------------
// Projects: which files make a game
// ---------------------------------------------------------------------------------------------------------------------

const PART_NAME = /^[a-z0-9_-]+\.ember$/;

/**
 * Finds a game. A DIR holds main.ember, or game/main.ember. A FILE is the main file, and the other *.ember files beside it are
 * the parts it may import. Returns { name, dir, entry (the name in `files`), files: {name: text}, shown: {name: path to show} }.
 */
export function loadProject(target, root = null) {
  const abs = root ? guardPath(root, target) : path.resolve(target);
  let st;
  try { st = fs.statSync(abs); } catch { throw new KitError('No such file or folder: ' + target); }
  let entryPath;
  if (st.isDirectory()) {
    const tries = [path.join(abs, 'main.ember'), path.join(abs, 'game', 'main.ember')];
    entryPath = tries.find((p) => fs.existsSync(p));
    if (!entryPath) throw new KitError('No game found in ' + target + ': expected main.ember or game/main.ember there.');
  } else entryPath = abs;
  const dir = path.dirname(entryPath);
  const base = path.basename(entryPath);
  const entry = PART_NAME.test(base) ? base : 'main.ember';
  const files = {}, shown = {};
  for (const f of fs.readdirSync(dir).sort()) {
    if (!PART_NAME.test(f) || f === base) continue;
    files[f] = fs.readFileSync(path.join(dir, f), 'utf8');
    shown[f] = displayPath(path.join(dir, f));
  }
  files[entry] = fs.readFileSync(entryPath, 'utf8');
  shown[entry] = displayPath(entryPath);
  const title = (/^\s*\/\/\s*@cart\.title:\s*(.+?)\s*$/m.exec(files[entry].split('\n').slice(0, 32).join('\n')) || [])[1] || path.basename(dir);
  return { name: displayPath(entryPath), dir, entry, files, shown, title };
}

function displayPath(p) {
  const rel = path.relative(process.cwd(), p);
  return (rel && !rel.startsWith('..') && !path.isAbsolute(rel) ? rel : p).split(path.sep).join('/');
}

/**
 * Keeps file access inside `root`: no `..` part, no absolute path outside, and the real path (after resolving links) inside.
 * Used by the MCP server; a command line run may pass --root to get the same.
 */
export function guardPath(root, p) {
  if (typeof p !== 'string' || !p || p.includes('\0')) throw new KitError('A path is needed.');
  if (p.split(/[\\/]+/).includes('..')) throw new KitError('The path "' + p + '" goes up with "..": only files inside the project folder can be used.');
  const realRoot = fs.realpathSync(root);
  const full = path.resolve(realRoot, p);
  // resolve links on the longest part that exists, so a link out of the folder is seen even for a file not written yet
  let probe = full, rest = '';
  while (!fs.existsSync(probe)) {
    const up = path.dirname(probe);
    if (up === probe) break;
    rest = path.join(path.basename(probe), rest);
    probe = up;
  }
  const real = path.join(fs.realpathSync(probe), rest);
  const rel = path.relative(realRoot, real);
  if (rel.startsWith('..') || path.isAbsolute(rel)) throw new KitError('The path "' + p + '" is outside the project folder: only files inside it can be used.');
  return real;
}

// ---------------------------------------------------------------------------------------------------------------------
// Keys: "right 30, right+a 4, wait 20, (left 5, a 2) x3"
// ---------------------------------------------------------------------------------------------------------------------

export const BUTTON_BITS = { left: 0, right: 1, up: 2, down: 3, a: 4, b: 5, start: 6, select: 7, x: 8, y: 9, l: 10, r: 11, l2: 12, r2: 13, l3: 18, r3: 19 };
const MAX_KEY_TICKS = 1000000;

function splitTop(s, sep) {
  const out = [];
  let depth = 0, cur = '';
  for (const c of s) {
    if (c === '(') depth++;
    if (c === ')') depth--;
    if (c === sep && depth === 0) { out.push(cur); cur = ''; } else cur += c;
  }
  out.push(cur);
  return out;
}

/** The segments of a key script: [{ mask, axes:[lx,ly,rx,ry], n }]. */
export function parseKeys(text) {
  // "random:SEED[:TICKS]" is the player of soak with that seed (what a soak finding prints to repeat itself)
  const rnd = /^\s*random:(\d+)(?::(\d+))?\s*$/.exec(String(text || ''));
  if (rnd) {
    const frames = randomPlayer(Number(rnd[1]), Number(rnd[2] || 3600));
    const segs = [];
    for (const f of frames) {
      const last = segs[segs.length - 1];
      if (last && last.mask === f.mask && last.axes.join() === f.axes.join()) last.n++; else segs.push({ mask: f.mask, axes: f.axes, n: 1 });
    }
    return segs;
  }
  const bad = (why) => { throw new KitError('Cannot read the keys "' + text + '": ' + why + '. Example: "right 30, right+a 4, wait 20, (left 5, a 2) x3". Buttons: ' + Object.keys(BUTTON_BITS).join(' ') + '.'); };
  let total = 0;
  const expand = (str, depth) => {
    if (depth > 8) bad('groups are nested too deep');
    const out = [];
    for (let item of splitTop(str, ',')) {
      item = item.trim().toLowerCase();
      if (!item) continue;
      let m = /^\((.*)\)\s*(?:[x*]\s*(\d+))?$/s.exec(item);
      if (m) {
        const inner = expand(m[1], depth + 1);
        const times = m[2] === undefined ? 1 : Number(m[2]);
        for (let i = 0; i < times; i++) {
          for (const seg of inner) { total += seg.n; if (total > MAX_KEY_TICKS) bad('more than ' + fmtInt(MAX_KEY_TICKS) + ' ticks'); out.push(seg); }
        }
        continue;
      }
      m = /^(.*?)(?:\s+(\d+))?$/.exec(item);
      const n = m[2] === undefined ? 1 : Number(m[2]);
      const name = m[1].replace(/\s*\+\s*/g, '+').trim();
      let mask = 0;
      const axes = [0, 0, 0, 0];
      if (name !== 'wait' && name !== 'none') {
        for (const part of name.split('+')) {
          let s;
          if (part in BUTTON_BITS) mask |= 1 << BUTTON_BITS[part];
          else if ((s = /^(ls|rs)=(-?\d+)\/(-?\d+)$/.exec(part))) {
            const k = s[1] === 'ls' ? 0 : 2;
            axes[k] = Math.max(-127, Math.min(127, Number(s[2])));
            axes[k + 1] = Math.max(-127, Math.min(127, Number(s[3])));
          } else bad('"' + part + '" is not a button (or a stick like ls=100/0)');
        }
      }
      total += n;
      if (total > MAX_KEY_TICKS) bad('more than ' + fmtInt(MAX_KEY_TICKS) + ' ticks');
      out.push({ mask, axes, n });
    }
    return out;
  };
  return expand(String(text || ''), 0);
}

/** One entry per tick. */
export function keyFrames(segments) {
  const frames = [];
  for (const s of segments) for (let i = 0; i < s.n; i++) frames.push({ mask: s.mask, axes: s.axes });
  return frames;
}

/** The segments back as a key script (for a soak finding that can be repeated). */
export function keysToText(frames) {
  const names = Object.entries(BUTTON_BITS);
  const out = [];
  for (let i = 0; i < frames.length;) {
    let j = i;
    while (j < frames.length && frames[j].mask === frames[i].mask && frames[j].axes.join() === frames[i].axes.join()) j++;
    const parts = names.filter(([, b]) => frames[i].mask & (1 << b)).map(([k]) => k);
    const a = frames[i].axes;
    if (a[0] || a[1]) parts.push('ls=' + a[0] + '/' + a[1]);
    if (a[2] || a[3]) parts.push('rs=' + a[2] + '/' + a[3]);
    out.push((parts.join('+') || 'wait') + ' ' + (j - i));
    i = j;
  }
  return out.join(', ');
}

// ---------------------------------------------------------------------------------------------------------------------
// Pictures: PNG, the screen as the page shows it, a contact sheet
// ---------------------------------------------------------------------------------------------------------------------

const CRC_TABLE = (() => {
  const t = new Uint32Array(256);
  for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; t[n] = c >>> 0; }
  return t;
})();
function crc32(buf) { let c = 0xffffffff; for (let i = 0; i < buf.length; i++) c = CRC_TABLE[(c ^ buf[i]) & 255] ^ (c >>> 8); return (c ^ 0xffffffff) >>> 0; }

/** An RGB image (w x h x 3 bytes) as a PNG. */
export function pngEncode(rgb, w, h) {
  const raw = Buffer.alloc((w * 3 + 1) * h);
  for (let y = 0; y < h; y++) { raw[y * (w * 3 + 1)] = 0; Buffer.from(rgb.buffer, rgb.byteOffset + y * w * 3, w * 3).copy(raw, y * (w * 3 + 1) + 1); }
  const chunk = (type, data) => {
    const b = Buffer.alloc(12 + data.length);
    b.writeUInt32BE(data.length, 0); b.write(type, 4, 'ascii'); data.copy(b, 8);
    b.writeUInt32BE(crc32(b.subarray(4, 8 + data.length)), 8 + data.length);
    return b;
  };
  const ihdr = Buffer.alloc(13);
  ihdr.writeUInt32BE(w, 0); ihdr.writeUInt32BE(h, 4); ihdr[8] = 8; ihdr[9] = 2;
  return Buffer.concat([Buffer.from([137, 80, 78, 71, 13, 10, 26, 10]), chunk('IHDR', ihdr), chunk('IDAT', zlib.deflateSync(raw)), chunk('IEND', Buffer.alloc(0))]);
}

/**
 * The picture as the page shows it with its effects off: each pixel's palette colour, shown at the screen backlight, or at the
 * light plane's value (0..100) where the game switched the plane on. (console/tools/lit.hpp is the same sum.)
 */
export function litFrame(fb, pal, plane, backlight, w, h, k) {
  const out = new Uint8Array(w * k * h * k * 3);
  const row = w * k * 3;
  for (let y = 0; y < h; y++) {
    for (let x = 0; x < w; x++) {
      const i = y * w + x;
      const level = plane && plane[i] <= 100 ? plane[i] : backlight;
      const r = level < 0 ? 0 : level > 100 ? 100 : level;
      const p = 4 * (fb[i] & 15);
      for (let dx = 0; dx < k; dx++) {
        const o = y * k * row + (x * k + dx) * 3;
        out[o] = (pal[p] * r + 50) / 100 | 0; out[o + 1] = (pal[p + 1] * r + 50) / 100 | 0; out[o + 2] = (pal[p + 2] * r + 50) / 100 | 0;
      }
    }
    for (let dy = 1; dy < k; dy++) out.copyWithin((y * k + dy) * row, y * k * row, y * k * row + row);
  }
  return out;
}

// a 3x5 font for the tick numbers under the sheet's pictures: digits and "t"
const GLYPHS = { 0: '111101101101111', 1: '010110010010111', 2: '111001111100111', 3: '111001111001111', 4: '101101111001001', 5: '111100111001111', 6: '111100111101111', 7: '111001001001001', 8: '111101111101111', 9: '111101111001111', t: '010111010010011', ' ': '000000000000000' };

function drawText(img, iw, x, y, s, scale, rgb) {
  for (const ch of s) {
    const g = GLYPHS[ch] || GLYPHS[' '];
    for (let gy = 0; gy < 5; gy++) for (let gx = 0; gx < 3; gx++) {
      if (g[gy * 3 + gx] !== '1') continue;
      for (let sy = 0; sy < scale; sy++) for (let sx = 0; sx < scale; sx++) {
        const o = ((y + gy * scale + sy) * iw + x + gx * scale + sx) * 3;
        img[o] = rgb[0]; img[o + 1] = rgb[1]; img[o + 2] = rgb[2];
      }
    }
    x += 4 * scale;
  }
}

/** Pictures [{tick, rgb, w, h}] in a grid, the tick number under each. */
export function contactSheet(shots, columns = 4) {
  const n = shots.length, w = shots[0].w, h = shots[0].h, pad = 6, label = 14;
  const cols = Math.min(columns, n), rows = Math.ceil(n / cols);
  const cw = w + pad, ch = h + label + pad;
  const iw = cols * cw + pad, ih = rows * ch + pad;
  const img = new Uint8Array(iw * ih * 3).fill(24);
  shots.forEach((s, i) => {
    const cx = pad + (i % cols) * cw, cy = pad + Math.floor(i / cols) * ch;
    for (let y = 0; y < h; y++) Buffer.from(s.rgb.buffer, s.rgb.byteOffset + y * w * 3, w * 3).copy(Buffer.from(img.buffer), (cy + y) * iw * 3 + cx * 3);
    drawText(img, iw, cx, cy + h + 3, 't' + s.tick, 2, [235, 235, 235]);
  });
  return { rgb: img, w: iw, h: ih };
}

// ---------------------------------------------------------------------------------------------------------------------
// The engine: one Ember Pocket in a WebAssembly module
// ---------------------------------------------------------------------------------------------------------------------

const ERROR_KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal', 'import']);
const MAX_GAME_TICKS = 3000000;
const SCREEN_W = 160, SCREEN_H = 144;

/** Engine loader: one factory, each call makes a fresh, separate console (nothing is shared between games). */
export class Engine {
  constructor(site) { this.site = site; this.factory = null; this.kind = null; }
  async load() {
    if (this.factory) return this.factory;
    const order = process.env.EMBER_KIT_ENGINE === 'js' ? ['ember_console_js.js'] : ['ember_console.js', 'ember_console_js.js'];
    let last = null;
    for (const rel of order) {
      const p = await this.site.file(rel);
      try {
        const factory = createRequire(p)(p);
        // prove it works here (the plain build needs WebAssembly exceptions; the other file is slower but runs anywhere)
        const probe = await factory({ print() {}, printErr() {} });
        if (typeof probe._ec_load !== 'function') throw new Error('not an Ember Pocket module');
        this.factory = factory; this.kind = rel; return factory;
      } catch (e) { last = e; }
    }
    throw new KitError('The engine from the site does not start on this Node (' + process.version + '): ' + (last && last.message || last) + '. Use Node 18 or newer.', 3);
  }
  async create(sink) {
    const f = await this.load();
    return f({ print: (t) => sink && sink(String(t)), printErr: (t) => sink && sink(String(t)) });
  }
}

export function parseDiag(text) {
  const out = [];
  for (const row of text.split('\n')) {
    if (!row) continue;
    const a = row.split('\t');
    out.push({ kind: a[0], line: Number(a[1]) || 0, col: Number(a[2]) || 0, msg: a.slice(3).join(' ') });
  }
  return out;
}

/** A hint line for a message, from the page's own editor help; '' when there is none. */
let hintEditor = null;
export function setHintSource(editor) { hintEditor = editor; }
function hintFor(msg) {
  let h = '';
  try { h = (hintEditor && hintEditor.hintFor(msg, [])) || ''; } catch { h = ''; }
  return h === 'See Console API.' ? 'look the name up with: node ember-kit.mjs docs "words"' : h;
}

/** Joins the files of a project the way the page does (its own bundler); import problems come back as errors. */
async function bundleProject(env, project) {
  const Bundle = await env.page.bundler();
  const b = Bundle.bundle({ files: project.files, entry: project.entry });
  const rows = (b.rows || []).map((r) => ({ file: project.shown[r.path] || r.path, line: r.line, col: r.col, kind: r.kind, msg: r.msg, hint: '' }));
  return { bundle: b, lookup: Bundle.lookup, errors: rows.filter((r) => r.kind === 'import'), warnings: rows.filter((r) => r.kind !== 'import') };
}

/**
 * One running game. Make it with Game.boot(); then step() or run(). It never throws for a problem of the game (a compile error
 * or a fault): those are in .compile and .fault. It throws KitError for wrong use.
 */
export class Game {
  static async boot(env, project, { seed = 42, savesDir = null, keep = null } = {}) {
    const g = new Game(env, project, { seed, savesDir });
    await g.start(keep);
    return g;
  }
  constructor(env, project, { seed, savesDir }) {
    this.env = env; this.project = project; this.seed = seed; this.savesDir = savesDir;
    this.tick = 0; this.fault = null; this.compile = null; this.M = null;
    this.peak = 0; this.sum = 0; this.trace = []; this.sounds = 0; this.soundList = [];
    this.budget = 2000000; this.maxTicksLeft = MAX_GAME_TICKS;
    this.stepTicks = 0; this.blobs = new Array(16).fill(null);
  }

  async start(keep) {
    this.sink = (line) => { this.engineText = (this.engineText || '') + line + '\n'; };
    this.M = await this.env.engine.create(this.sink);
    const M = this.M;
    const c = await bundleProject(this.env, this.project);
    this.bundle = c.bundle;
    this.lookup = c.lookup;
    this.compile = { ok: false, errors: c.errors, warnings: c.warnings, ms: 0 };
    if (c.errors.length) return;
    const bytes = enc.encode(c.bundle.text);
    const t0 = process.hrtime.bigint();
    const p = M._ec_src_buffer(bytes.length);
    if (!p) { this.compile.errors.push({ file: this.project.name, line: 0, col: 0, kind: 'load', msg: 'the game is too large for the console (over 1 MiB)', hint: '' }); return; }
    M.HEAPU8.set(bytes, p);
    M._ec_set_seed(this.seed | 0);
    if (typeof M._ec_set_backend === 'function') M._ec_set_backend(1);   // the interpreter: the same results as every backend, nothing to wait for
    if (keep && keep.saves) this.writeSlots(keep.saves);
    else if (this.savesDir) this.writeSlots(this.readSavesDir().slots);
    const rc = M._ec_load(bytes.length, 1);
    this.compile.ms = Number(process.hrtime.bigint() - t0) / 1e6;
    const diag = parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    const editor = await this.env.page.editor();
    setHintSource(editor);
    const shape = (d) => {
      const w = this.where(d.line);
      return { file: w.file, line: w.line, col: d.col, kind: d.kind, msg: d.msg, hint: hintFor(d.msg) };
    };
    const errs = diag.filter((d) => ERROR_KINDS.has(d.kind)).map(shape);
    this.compile.warnings.push(...diag.filter((d) => !ERROR_KINDS.has(d.kind) && d.kind !== 'trap').map(shape));
    this.budget = M._ec_stat(5) || this.budget;
    if (rc === -1 || errs.length) { this.compile.errors = errs.length ? errs : [{ file: this.project.name, line: 0, col: 0, kind: 'load', msg: 'the game did not load', hint: '' }]; return; }
    this.compile.ok = true;
    if (rc === -2 || rc > 0) { this.faultFrom(diag, 'start'); }   // @entry itself failed
    this.provideBlobs(keep);
    this.collect();
  }

  /** A line of the joined text as the file and line the person wrote. */
  where(line) {
    const hit = this.lookup && this.bundle ? this.lookup(this.bundle.map, line) : null;
    return hit ? { file: this.project.shown[hit.path] || hit.path, line: hit.line } : { file: this.project.name, line };
  }

  get loaded() { return !!(this.compile && this.compile.ok); }

  // ---- saves: 64 numbers, and big blobs kept in memory (and in --saves DIR) ----
  slots() { const M = this.M, n = M._ec_save_count(), p = M._ec_saves() >> 2; return Array.from(M.HEAP32.subarray(p, p + n)); }
  writeSlots(a) { const M = this.M, n = M._ec_save_count(), p = M._ec_saves() >> 2; for (let i = 0; i < n; i++) M.HEAP32[p + i] = (a[i] | 0); }
  readSavesDir() {
    try { const j = JSON.parse(fs.readFileSync(path.join(this.savesDir, 'slots.json'), 'utf8')); return { slots: Array.isArray(j.slots) ? j.slots : [] }; } catch { return { slots: [] }; }
  }
  provideBlobs(keep) {
    const M = this.M;
    if (typeof M._ec_blob_provide !== 'function') return;
    for (let s = 0; s < 16; s++) {
      let bytes = keep && keep.blobs ? keep.blobs[s] : null;
      if (!bytes && this.savesDir) { try { bytes = fs.readFileSync(path.join(this.savesDir, 'blob-' + s + '.bin')); } catch { bytes = null; } }
      if (bytes && bytes.length) { this.blobs[s] = bytes; M.HEAPU8.set(bytes, M._ec_blob_buffer(s)); M._ec_blob_provide(s, bytes.length, 2, 1); }
      else M._ec_blob_provide(s, 0, 0, 0);
    }
  }
  pumpBlobs() {
    const M = this.M;
    if (typeof M._ec_blob_pending !== 'function') return;
    for (let s = 0; s < 16; s++) {
      if (!M._ec_blob_pending(s)) continue;
      const n = M._ec_blob_len(s), counter = M._ec_blob_counter(s) >>> 0, p = M._ec_blob_data(s);
      const bytes = Buffer.from(M.HEAPU8.slice(p, p + n));
      M._ec_blob_taken(s);
      this.blobs[s] = bytes;
      M._ec_blob_done(s, counter, 1);
    }
  }
  persistSaves() {
    if (!this.savesDir || !this.loaded) return;
    fs.mkdirSync(this.savesDir, { recursive: true });
    writeFileAtomic(path.join(this.savesDir, 'slots.json'), JSON.stringify({ slots: this.slots() }) + '\n');
    this.blobs.forEach((b, s) => { if (b && b.length) writeFileAtomic(path.join(this.savesDir, 'blob-' + s + '.bin'), b); });
  }

  // ---- running ----
  faultFrom(diag, phase) {
    const rec = diag.filter((d) => d.kind === 'trap').pop();
    const msg = rec ? rec.msg : 'the game stopped with a fault';
    const line = rec && rec.line > 0 ? rec.line : this.M._ec_stat(11);
    const w = line > 0 ? this.where(line) : { file: this.project.name, line: 0 };
    this.fault = { tick: this.tick, message: msg, file: w.file, line: w.line, phase, hint: hintFor(msg) };
  }

  collect() {
    const M = this.M;
    const n = M._ec_log_len();
    if (n > 0) {
      for (const text of M.UTF8ToString(M._ec_log_ptr(), n).split('\n')) if (text && this.trace.length < 5000) this.trace.push({ tick: this.tick, text });
      M._ec_log_clear();
    }
  }

  /** One tick with these buttons. Returns false once the game has stopped with a fault. */
  step(mask = 0, axes = [0, 0, 0, 0]) {
    if (!this.loaded) throw new KitError('The game did not compile, so it cannot run. Use check to see why.', 1);
    if (this.fault) return false;
    if (--this.maxTicksLeft < 0) throw new KitError('More than ' + fmtInt(MAX_GAME_TICKS) + ' ticks in one run: stop it earlier.', 2);
    const M = this.M;
    const rc = M._ec_tick_ex(mask & 0xfffff, axes[0] | 0, axes[1] | 0, axes[2] | 0, axes[3] | 0);
    this.tick++;
    const units = M._ec_stat(1);
    this.peak = Math.max(this.peak, units);
    this.sum += units;
    const heard = M._ec_audio_music();
    if (heard > 0) {
      this.sounds += heard;
      const p = M._ec_audio_ptr() >> 2;
      for (let i = 0; i < heard && this.soundList.length < 200; i++) this.soundList.push({ tick: this.tick, wave: M.HEAP32[p + i * 5] & 7, f0: M.HEAP32[p + i * 5 + 1], f1: M.HEAP32[p + i * 5 + 2], ms: M.HEAP32[p + i * 5 + 3] });
    }
    this.collect();
    this.pumpBlobs();
    if (rc === 1) { this.faultFrom(parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())), 'tick'); return false; }
    if (rc === 2 && this.tick === 1) { this.fault = { tick: 1, message: 'the game has no @on_tick function, so nothing runs', file: this.project.name, line: 0, phase: 'tick', hint: '' }; return false; }
    return true;
  }

  /** Runs every frame of a key script (and stops early at a fault). */
  runFrames(frames, onTick) {
    for (const f of frames) { if (!this.step(f.mask, f.axes)) return false; if (onTick) onTick(this.tick); }
    return true;
  }

  /** The screen now: { rgb, w, h } at `scale` times, with the light plane as the page shows it. */
  picture(scale = 3) {
    const M = this.M;
    const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + SCREEN_W * SCREEN_H);
    const pal = M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64);
    const d = M._ec_display ? M.HEAPU8.slice(M._ec_display(), M._ec_display() + 16) : null;
    const backlight = d ? d[1] : 100;
    const plane = d && d[2] === 1 && M._ec_light_plane ? M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + SCREEN_W * SCREEN_H) : null;
    return { rgb: litFrame(fb, pal, plane, backlight, SCREEN_W, SCREEN_H, scale), w: SCREEN_W * scale, h: SCREEN_H * scale };
  }
  pixel(x, y) {
    if (!(x >= 0 && x < SCREEN_W && y >= 0 && y < SCREEN_H)) throw new KitError('pixel(' + x + ', ' + y + '): the screen is ' + SCREEN_W + ' x ' + SCREEN_H + '.');
    return this.M.HEAPU8[this.M._ec_framebuffer() + (y | 0) * SCREEN_W + (x | 0)];
  }
  frameHash() { return this.M._ec_stat(3); }

  /** A global of the game: number, bool, `name[i]` of an array, a list or a map (needs a module with ec_watch). */
  get(name) {
    const M = this.M;
    if (typeof M._ec_watch !== 'function') throw new KitError('This engine is too old to read game values (no ec_watch). Run "node ember-kit.mjs update" to fetch the current one.');
    const bytes = enc.encode(String(name));
    const p = M._ec_watch_buffer(bytes.length);
    if (!p) throw new KitError('get(): the name is too long.');
    M.HEAPU8.set(bytes, p);
    const q = M._ec_watch(bytes.length);
    if (!q) throw new KitError("get('" + name + "'): no readable global with that name. Numbers, bools, floats, array elements like name[3], lists and maps can be read; use the name as written in the game (a global of an imported file keeps its own name).");
    return parseWatch(M.UTF8ToString(q));
  }

  cost() {
    const budget = this.budget;
    return { last: this.M ? this.M._ec_stat(1) : 0, peak: this.peak, mean: this.tick ? this.sum / this.tick : 0, budget, peakPct: this.peak / budget * 100, meanPct: this.tick ? this.sum / this.tick / budget * 100 : 0 };
  }
}

/** The text of ec_watch as a value: a number, a bool, null (none), { len, items, more } for a list, { len, entries, more } for a map. */
export function parseWatch(t) {
  const num = (s) => {
    if (s === 'none') return null;
    if (s === 'true') return true;
    if (s === 'false') return false;
    if (/^-?\d+$/.test(s)) { const n = Number(s); return Number.isSafeInteger(n) ? n : BigInt(s); }
    const f = Number(s);
    return Number.isNaN(f) ? s : f;
  };
  let m = /^(\d+)\[(.*)\]$/s.exec(t);
  if (m) {
    const more = m[2].endsWith('..');   // more than 8: the text ends in ".." right after the 8th value
    const parts = (more ? m[2].slice(0, -2) : m[2]) === '' ? [] : (more ? m[2].slice(0, -2) : m[2]).split(',');
    return { len: Number(m[1]), items: parts.map(num), more };
  }
  m = /^(\d+)\{(.*)\}$/s.exec(t);
  if (m) {
    const more = m[2].endsWith('..');
    const inner = more ? m[2].slice(0, -2) : m[2];
    const parts = inner === '' ? [] : inner.split(',');
    const entries = {};
    for (const part of parts) { const i = part.lastIndexOf(':'); entries[part.slice(0, i).replace(/^"|"$/g, '')] = num(part.slice(i + 1)); }
    return { len: Number(m[1]), entries, more };
  }
  return num(t);
}

// ---------------------------------------------------------------------------------------------------------------------
// The environment every command works in
// ---------------------------------------------------------------------------------------------------------------------

export function makeEnv({ siteUrl, offline = false, say = () => {}, root = null, outDir = null } = {}) {
  const kept = siteUrl || process.env.EMBER_SITE ? null : (readInstalled(root || process.env.CLAUDE_PROJECT_DIR || process.cwd()) || {}).site;
  const site = new Site(siteUrl || process.env.EMBER_SITE || kept || DEFAULT_SITE, { offline: offline || process.env.EMBER_KIT_OFFLINE === '1', say });
  return { site, page: new PageCode(site), engine: new Engine(site), say, root, outDir: outDir || '.ember-kit/out' };
}

function outPath(env, ...parts) {
  const rel = path.join(env.outDir, ...parts);
  return env.root ? guardPath(env.root, rel) : path.resolve(rel);
}

function formatProblems(list, max = 12) {
  const lines = list.slice(0, max).map((e) => e.file + ':' + e.line + ':' + e.col + ': ' + e.msg + (e.hint ? '  (' + e.hint + ')' : ''));
  if (list.length > max) lines.push('... and ' + (list.length - max) + ' more');
  return lines;
}

function boot(env, target, opts = {}) {
  const project = loadProject(target, env.root);
  return Game.boot(env, project, opts);
}

// ---------------------------------------------------------------------------------------------------------------------
// Commands. Each returns { ok, code, text, data, images:[paths] } and never prints.
// ---------------------------------------------------------------------------------------------------------------------

export async function cmdCheck(env, { path: target }) {
  if (!target) throw new KitError('check needs a game: check FILE or check DIR');
  const t0 = Date.now();
  const g = await boot(env, target);
  const c = g.compile;
  const files = (g.bundle.included && g.bundle.included.length) || 1;
  if (c.ok) {
    const lines = ['check ' + g.project.name + ': ok (' + plural(files, 'file') + ', ' + fmtInt(g.bundle.bytes) + ' bytes, compiled in ' + Math.round(c.ms) + ' ms)'];
    if (c.warnings.length) lines.push(...formatProblems(c.warnings.map((w) => ({ ...w, msg: 'warning: ' + w.msg }))));
    return { ok: true, code: 0, text: lines.join('\n'), data: { ok: true, files, ms: Date.now() - t0, warnings: c.warnings } };
  }
  const lines = ['check ' + g.project.name + ': ' + plural(c.errors.length, 'problem') + ' (fix the first one, then run again; later ones often follow from it)', ...formatProblems(c.errors)];
  return { ok: false, code: 1, text: lines.join('\n'), data: { ok: false, errors: c.errors, warnings: c.warnings } };
}

function parseShots(spec, total) {
  if (spec === undefined || spec === null || spec === '' || spec === 'last') return [total];
  const every = /^every:(\d+)$/.exec(String(spec));
  if (every) { const n = Number(every[1]); if (n < 1) throw new KitError('--shots every:N needs N of 1 or more.'); const a = []; for (let t = 0; t <= total; t += n) a.push(t); if (a[a.length - 1] !== total) a.push(total); return a; }
  const out = [];
  for (const part of String(spec).split(',')) {
    const t = part.trim() === 'last' ? total : Number(part);
    if (!Number.isInteger(t) || t < 0) throw new KitError('--shots wants tick numbers like 0,60,120 or every:30 (got "' + part + '").');
    out.push(Math.min(t, total));
  }
  return [...new Set(out)].sort((a, b) => a - b);
}

function costLine(g, editor) {
  const c = g.cost();
  const hand = editor ? editor.tickCost.costOf(c.peak, false) : null;
  const web = editor ? editor.tickCost.costOf(c.peak, true) : null;
  let s = 'cost: peak ' + fmtPct(c.peakPct) + ' of the tick budget (' + fmtInt(c.peak) + ' of ' + fmtInt(c.budget) + ' units), mean ' + fmtPct(c.meanPct);
  const ms = (x) => (x < 0.1 ? x.toFixed(2) : x.toFixed(1));
  if (hand) s += '; peak about ' + ms(hand.handheldMs) + ' ms on the handheld, ' + ms(web.browserMs) + ' ms in the browser (a frame is 16.7 ms)';
  return s;
}

function listWatch(g, names) {
  return names.map((n) => {
    try { const v = g.get(n); return n + '=' + (typeof v === 'object' && v ? JSON.stringify(v, (k, x) => (typeof x === 'bigint' ? String(x) : x)) : String(v)); }
    catch (e) { return n + '=? (' + (e instanceof KitError ? e.message : 'cannot read') + ')'; }
  });
}

export async function cmdPlay(env, a) {
  if (!a.path) throw new KitError('play needs a game: play FILE --keys "right 30" ...');
  const seed = a.seed === undefined ? 42 : Number(a.seed);
  if (!Number.isInteger(seed)) throw new KitError('--seed needs a whole number.');
  const segments = parseKeys(a.keys || '');
  const frames = keyFrames(segments);
  let ticks = a.ticks === undefined ? (frames.length || 60) : Number(a.ticks);
  if (!Number.isInteger(ticks) || ticks < 0 || ticks > MAX_GAME_TICKS) throw new KitError('--ticks needs a whole number from 0 to ' + fmtInt(MAX_GAME_TICKS) + '.');
  const wanted = parseShots(a.shots, ticks);
  const watch = a.watch ? String(a.watch).split(',').map((s) => s.trim()).filter(Boolean) : [];
  const savesDir = a.saves ? (env.root ? guardPath(env.root, a.saves) : path.resolve(a.saves)) : null;
  const g = await boot(env, a.path, { seed, savesDir });
  if (!g.loaded) {
    return { ok: false, code: 1, text: 'play ' + g.project.name + ': does not compile.\n' + formatProblems(g.compile.errors).join('\n'), data: { ok: false, errors: g.compile.errors } };
  }
  const shots = [], watched = [];
  const snap = (t) => {
    if (wanted.includes(t) && !shots.some((s) => s.tick === t)) shots.push({ tick: t, ...g.picture(3) });
    if (watch.length && wanted.includes(t)) watched.push('t' + t + ' ' + listWatch(g, watch).join(' '));
  };
  snap(0);
  for (let t = 0; t < ticks; t++) {
    const f = frames[t] || { mask: 0, axes: [0, 0, 0, 0] };
    if (!g.step(f.mask, f.axes)) break;
    snap(g.tick);
  }
  if (g.fault) { if (!shots.some((s) => s.tick === g.tick)) { wanted.push(g.tick); snap(g.tick); } }   // the picture at the fault is always kept
  else if (!shots.some((s) => s.tick === g.tick) && wanted.includes(ticks)) snap(g.tick);
  g.persistSaves();
  const files = [];
  const dir = outPath(env);
  for (const s of shots) { const f = path.join(dir, 'shot-' + String(s.tick).padStart(6, '0') + '.png'); writeFileAtomic(f, pngEncode(s.rgb, s.w, s.h)); files.push(displayPath(f)); s.file = displayPath(f); }
  let sheet = null;
  if (shots.length > 1 || a.sheet) {
    const sh = contactSheet(shots.map((s) => ({ tick: s.tick, rgb: s.rgb, w: s.w, h: s.h })), 4);
    const sheetFile = a.sheet ? (env.root ? guardPath(env.root, a.sheet) : path.resolve(a.sheet)) : path.join(dir, 'sheet.png');
    writeFileAtomic(sheetFile, pngEncode(sh.rgb, sh.w, sh.h));
    sheet = displayPath(sheetFile);
  }
  const editor = await env.page.editor();
  const lines = [];
  const head = 'play ' + g.project.name + ': ' + plural(g.tick, 'tick') + ' (' + (g.tick / 60).toFixed(1) + ' s of play), seed ' + seed;
  if (g.fault) {
    lines.push(head, 'FAULT at tick ' + g.fault.tick + ': ' + g.fault.message + (g.fault.line > 0 ? '  at ' + g.fault.file + ':' + g.fault.line : '') + (g.fault.hint ? '\n  ' + g.fault.hint : ''));
  } else lines.push(head, 'result: ok, no fault');
  lines.push(costLine(g, editor));
  lines.push('sound: ' + (g.sounds ? plural(g.sounds, 'sound') + ' started' : 'none started'));
  if (g.trace.length) {
    // the same line again and again (a game that traces every tick) is one line with a count
    const runs = [];
    for (const t of g.trace) {
      const last = runs[runs.length - 1];
      if (last && last.text === t.text) { last.to = t.tick; last.n++; } else runs.push({ from: t.tick, to: t.tick, text: t.text, n: 1 });
    }
    const show = runs.length > 12 ? [...runs.slice(0, 8), null, ...runs.slice(-3)] : runs;
    lines.push('trace: ' + plural(g.trace.length, 'line') + (runs.length > 12 ? ' (first 8 and last 3 kinds)' : ''));
    for (const r of show) lines.push(r ? '  t' + r.from + (r.n > 1 ? '..t' + r.to : '') + ': ' + r.text + (r.n > 1 ? '  (x' + r.n + ')' : '') : '  ...');
  }
  if (watched.length) lines.push('watch:', ...watched.map((w) => '  ' + w));
  if (files.length) lines.push('pictures: ' + (files.length > 4 ? files.length + ' files in ' + displayPath(dir) : files.join(', ')));
  if (sheet) lines.push('sheet: ' + sheet);
  return {
    ok: !g.fault, code: g.fault ? 1 : 0, text: lines.join('\n'), images: sheet ? [sheet] : files.slice(-1), imageFiles: files, sheet,
    data: { ticks: g.tick, seed, fault: g.fault, cost: g.cost(), sounds: g.sounds, trace: g.trace, watch: watched, shots: shots.map((s) => ({ tick: s.tick, file: s.file })), sheet },
  };
}

// ---- test ----

class ExpectError extends Error { constructor(m) { super(m); this.name = 'ExpectError'; } }
function show(v) { return typeof v === 'bigint' ? String(v) + 'n' : typeof v === 'object' ? JSON.stringify(v, (k, x) => (typeof x === 'bigint' ? String(x) : x)) : String(v); }
const same = (a, b) => (a === b) || (typeof a === 'object' && typeof b === 'object' && show(a) === show(b));

/** A small expect: expect(v).toBe(x), .toEqual(x), .toBeGreaterThan(x), .toBeLessThan(x), .toBeTruthy(), .toContain(x), .not. */
export function expect(value) {
  const make = (negate) => {
    const check = (ok, text) => { if (negate ? ok : !ok) throw new ExpectError('expected ' + show(value) + (negate ? ' not ' : ' ') + text); };
    return {
      toBe: (x) => check(Object.is(value, x), 'to be ' + show(x)),
      toEqual: (x) => check(same(value, x), 'to equal ' + show(x)),
      toBeGreaterThan: (x) => check(value > x, 'to be greater than ' + show(x)),
      toBeLessThan: (x) => check(value < x, 'to be less than ' + show(x)),
      toBeAtLeast: (x) => check(value >= x, 'to be at least ' + show(x)),
      toBeAtMost: (x) => check(value <= x, 'to be at most ' + show(x)),
      toBeTruthy: () => check(!!value, 'to be true'),
      toContain: (x) => check(value != null && (typeof value === 'string' ? value.includes(x) : Array.isArray(value) ? value.some((v) => same(v, x)) : false), 'to contain ' + show(x)),
    };
  };
  const api = make(false);
  api.not = make(true);
  return api;
}
expect.fail = (message) => { throw new ExpectError(message || 'failed'); };

/** What a test is given: the running game with the steps a player has. */
export class TestGame {
  constructor(env, game, ctx) { this.env = env; this.g = game; this.ctx = ctx; this.shotCount = 0; }
  get tick() { return this.g.tick; }
  get fault() { this.faultSeen = true; return this.g.fault; }
  get saves() { return this.g.slots(); }
  alive() {
    if (this.g.fault) throw new ExpectError('the game stopped with a fault at tick ' + this.g.fault.tick + ': ' + this.g.fault.message + (this.g.fault.line > 0 ? ' (' + this.g.fault.file + ':' + this.g.fault.line + ')' : ''));
  }
  /** Hold buttons for n ticks: hold('right+a', 30). Without n the first argument is a whole key script: hold('right 30, a 2'). */
  hold(keys, n) {
    const text = n === undefined ? String(keys) : (Array.isArray(keys) ? keys.join('+') : String(keys)) + ' ' + n;
    this.alive();
    for (const f of keyFrames(parseKeys(text))) { if (!this.g.step(f.mask, f.axes)) break; }   // a fault stops it; look at game.fault
    return this;
  }
  press(key) { this.hold(key, 1); return this.wait(1); }
  wait(n = 1) { return this.hold('wait', n); }
  get(name) { return this.g.get(name); }
  pixel(x, y) { return this.g.pixel(x, y); }
  log() { return this.g.trace.map((t) => t.text); }
  cost() { return this.g.cost(); }
  /** Saves a picture (3x) as .ember-kit/out/<test>-<name>.png and gives its path. */
  shot(name) {
    const clean = String(name || 'shot' + this.shotCount++).replace(/[^A-Za-z0-9_-]+/g, '_');
    const f = path.join(this.ctx.dir, this.ctx.test.replace(/[^A-Za-z0-9_-]+/g, '_') + '-' + clean + '.png');
    const p = this.g.picture(3);
    writeFileAtomic(f, pngEncode(p.rgb, p.w, p.h));
    return f;
  }
  /** Runs one tick at a time until fn(game) is true; gives the ticks it took. Fails after maxTicks. */
  until(fn, maxTicks = 600) {
    this.alive();
    const start = this.g.tick;
    for (let i = 0; i <= maxTicks; i++) {
      if (fn(this)) return this.g.tick - start;
      if (i === maxTicks) break;
      if (!this.g.step(0)) break;
    }
    this.alive();
    throw new ExpectError('the condition was not true after ' + maxTicks + ' ticks');
  }
  /** A new game from the start, same seed. restart({ keepSaves: true }) keeps the save slots and big saves. */
  async restart({ keepSaves = false } = {}) {
    const keep = keepSaves ? { saves: this.g.slots(), blobs: this.g.blobs } : null;
    this.g = await Game.boot(this.env, this.g.project, { seed: this.g.seed, savesDir: null, keep });
    if (!this.g.loaded) throw new ExpectError('the game does not compile after restart');
    return this;
  }
}

export async function cmdTest(env, a) {
  const cwd = env.root || process.cwd();
  let files = (a.files || []).map((f) => (env.root ? guardPath(env.root, f) : path.resolve(f)));
  if (!files.length) {
    const dir = path.join(cwd, 'tests');
    files = fs.existsSync(dir) ? fs.readdirSync(dir).filter((f) => /\.test\.mjs$/.test(f)).sort().map((f) => path.join(dir, f)) : [];
  }
  if (!files.length) throw new KitError('No tests found: write tests/NAME.test.mjs (node ember-kit.mjs init makes tests/first.test.mjs).');
  const seed = a.seed === undefined ? 42 : Number(a.seed);
  const results = [];
  const outDir = outPath(env, 'tests');
  for (const file of files) {
    let mod;
    try { mod = await import(pathToFileURL(file).href + '?t=' + Date.now()); } catch (e) {
      results.push({ file: displayPath(file), name: '(loading the file)', ok: false, message: 'cannot load: ' + (e && e.message || e) });
      continue;
    }
    const tests = mod.tests || mod.default;
    if (!tests || typeof tests !== 'object') { results.push({ file: displayPath(file), name: '(loading the file)', ok: false, message: 'export an object of tests: export const tests = { "name": async (game) => { ... } }' }); continue; }
    const gamePath = typeof mod.game === 'string' ? path.resolve(path.dirname(file), mod.game) : defaultGame(cwd);
    for (const [name, fn] of Object.entries(tests)) {
      if (typeof fn !== 'function') continue;
      const r = { file: displayPath(file), name, ok: true, message: '', ticks: 0 };
      try {
        const game = await boot(env, gamePath, { seed });
        if (!game.loaded) { r.ok = false; r.message = 'the game does not compile:\n    ' + formatProblems(game.compile.errors, 5).join('\n    '); results.push(r); continue; }
        const tg = new TestGame(env, game, { dir: outDir, test: name });
        await fn(tg, expect);
        r.ticks = tg.g.tick;
        if (tg.g.fault && !tg.faultSeen) {   // a fault the test never looked at still fails it
          r.ok = false; r.message = 'the game stopped with a fault at tick ' + tg.g.fault.tick + ': ' + tg.g.fault.message + (tg.g.fault.line > 0 ? ' (' + tg.g.fault.file + ':' + tg.g.fault.line + ')' : ''); }
      } catch (e) {
        r.ok = false;
        r.message = (e && e.message) || String(e);
        if (!(e instanceof ExpectError) && !(e instanceof KitError)) r.message = (e && e.name || 'Error') + ': ' + r.message;
        const at = new RegExp(path.basename(file).replace(/[.*+?^${}()|[\]\\]/g, '\\$&') + '(?:\\?[^:\\s)]*)?:(\\d+):\\d+').exec(e && e.stack || '');
        if (at) r.message += '  (' + displayPath(file) + ':' + at[1] + ')';
      }
      results.push(r);
    }
  }
  const failed = results.filter((r) => !r.ok);
  const lines = [failed.length ? 'test: ' + failed.length + ' of ' + results.length + ' failed' : 'test: ' + plural(results.length, 'test') + ' passed'];
  for (const r of results) lines.push((r.ok ? '  ok   ' : '  FAIL ') + r.file + ' > ' + r.name + (r.ok ? '' : '\n         ' + r.message.split('\n').join('\n         ')));
  return { ok: !failed.length, code: failed.length ? 1 : 0, text: lines.join('\n'), data: { passed: results.length - failed.length, failed: failed.length, results } };
}

function defaultGame(cwd) {
  for (const p of ['game/main.ember', 'main.ember']) if (fs.existsSync(path.join(cwd, p))) return path.join(cwd, p);
  throw new KitError('No game found for the tests: put it at game/main.ember (or export const game = "path" from the test file).');
}

// ---- soak ----

/** A small repeatable random generator. */
export function rng(seed) { let s = seed >>> 0; return () => { s = (s + 0x6d2b79f5) >>> 0; let t = s; t = Math.imul(t ^ (t >>> 15), t | 1); t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; }; }

/** A random player: short holds of the buttons the cart might use (directions, A, B, sometimes Start). */
export function randomPlayer(seed, ticks) {
  const r = rng(seed);
  const pool = ['up', 'down', 'left', 'right', 'a', 'b', 'x', 'y'];
  const frames = [];
  while (frames.length < ticks) {
    const n = 1 + Math.floor(r() * 24);
    let mask = 0;
    if (r() < 0.8) { const k = 1 + Math.floor(r() * 2); for (let i = 0; i < k; i++) mask |= 1 << BUTTON_BITS[pool[Math.floor(r() * pool.length)]]; }
    if (r() < 0.03) mask |= 1 << BUTTON_BITS.start;
    for (let i = 0; i < n && frames.length < ticks; i++) frames.push({ mask, axes: [0, 0, 0, 0] });
  }
  return frames;
}

export async function cmdSoak(env, a) {
  if (!a.path) throw new KitError('soak needs a game: soak FILE [--runs 50] [--ticks 3600]');
  const runs = a.runs === undefined ? 50 : Number(a.runs), ticks = a.ticks === undefined ? 3600 : Number(a.ticks);
  const seed0 = a.seed === undefined ? 1 : Number(a.seed);
  if (![runs, ticks, seed0].every(Number.isInteger) || runs < 1 || ticks < 1 || runs > 2000 || ticks > 300000) throw new KitError('soak: --runs 1..2000, --ticks 1..300000, --seed a whole number.');
  const project = loadProject(a.path, env.root);
  const findings = [];
  let still = 0, near = 0, worst = 0;
  const started = Date.now();
  for (let i = 0; i < runs; i++) {
    const seed = seed0 + i;
    const g = await Game.boot(env, project, { seed });
    if (!g.loaded) return { ok: false, code: 1, text: 'soak ' + project.name + ': does not compile.\n' + formatProblems(g.compile.errors).join('\n'), data: { ok: false, errors: g.compile.errors } };
    const frames = randomPlayer(seed, ticks);
    const hashes = new Set();
    let ranTo = 0;
    for (const f of frames) {
      if (!g.step(f.mask, f.axes)) break;
      ranTo = g.tick;
      if (g.tick % 30 === 0) hashes.add(g.frameHash());
    }
    const c = g.cost();
    worst = Math.max(worst, c.peakPct);
    const upTo = g.fault ? g.fault.tick : ranTo;
    const repeat = 'node ember-kit.mjs play ' + project.name + ' --seed ' + seed + ' --ticks ' + upTo + ' --keys random:' + seed + ':' + ticks;
    if (g.fault) findings.push({ kind: 'fault', seed, tick: g.fault.tick, message: g.fault.message, at: g.fault.file + ':' + g.fault.line, repeat });
    else {
      if (c.peakPct > 90) { near++; findings.push({ kind: 'over-budget', seed, peakPct: c.peakPct, message: 'a tick used ' + fmtPct(c.peakPct) + ' of the budget', repeat }); }
      if (ticks >= 300 && hashes.size <= 1) { still++; findings.push({ kind: 'frozen-picture', seed, message: 'the picture never changed in ' + ticks + ' ticks (is the game waiting for a button the random player never pressed? that is fine for a title screen)', repeat }); }
    }
  }
  const faults = findings.filter((f) => f.kind === 'fault');
  const lines = ['soak ' + project.name + ': ' + plural(runs, 'run') + ' of ' + fmtInt(ticks) + ' ticks (seeds ' + seed0 + '..' + (seed0 + runs - 1) + '), ' + ((Date.now() - started) / 1000).toFixed(1) + ' s; worst peak cost ' + fmtPct(worst) + ' of the budget'];
  lines.push(findings.length ? plural(faults.length, 'fault') + ', ' + plural(near, 'run') + ' near the budget, ' + plural(still, 'run') + ' with a frozen picture' : 'no faults, nothing near the budget, the picture moves in every run');
  for (const f of findings.slice(0, 6)) lines.push('  seed ' + f.seed + ': ' + f.kind + (f.tick ? ' at tick ' + f.tick : '') + ': ' + f.message + (f.at ? '  at ' + f.at : '') + '\n    repeat: ' + f.repeat);
  if (findings.length > 6) lines.push('  ... and ' + (findings.length - 6) + ' more findings');
  const bad = faults.length > 0 || near > 0;
  return { ok: !bad, code: bad ? 1 : 0, text: lines.join('\n'), data: { runs, ticks, findings, worstPct: worst } };
}

// ---- docs ----

export async function cmdDocs(env, a) {
  const editor = await env.page.editor();
  const D = await env.page.docs();
  const words = String(a.query || '').toLowerCase().split(/[^a-z0-9_@]+/).filter(Boolean);
  if (a.list || !words.length) {
    const lines = ['docs: pages of the guide (ask with words, e.g. docs "spr_fit" or docs "light plane"):'];
    for (const p of D.pages) lines.push('  ' + p.path + ' - ' + (p.title || p.label));
    lines.push('  and ' + editor.NATIVES.length + ' natives (cls, rect, spr, btn, ...): docs "native name"');
    return { ok: true, code: 0, text: lines.join('\n'), data: { pages: D.pages.map((p) => p.path) } };
  }
  const hits = [];
  for (const n of editor.NATIVES) {
    const hay = (n[0] + ' ' + n[1] + ' ' + n[2]).toLowerCase();
    let score = 0;
    for (const w of words) { if (n[0].toLowerCase() === w) score += 20; else if (n[0].toLowerCase().includes(w)) score += 6; else if (hay.includes(w)) score += 2; else { score = 0; break; } }
    if (score) hits.push({ score: score + 3, text: n[1] + '  -  ' + n[2], where: 'native' });
  }
  for (const p of D.pages) {
    let heading = p.title || p.label;
    const chunks = [];
    let cur = [];
    for (const line of p.text.split('\n')) {
      const h = /^#{1,4}\s+(.*)$/.exec(line);
      if (h) { if (cur.length) chunks.push({ heading, text: cur.join('\n') }); heading = h[1]; cur = []; } else cur.push(line);
    }
    if (cur.length) chunks.push({ heading, text: cur.join('\n') });
    for (const c of chunks) {
      const low = (c.heading + '\n' + c.text).toLowerCase();
      let score = 0;
      for (const w of words) { const n = low.split(w).length - 1; if (!n) { score = 0; break; } score += Math.min(n, 5) + (c.heading.toLowerCase().includes(w) ? 6 : 0); }
      if (score) hits.push({ score, text: '[' + p.path + '] ' + c.heading + '\n' + c.text.split('\n').filter((l) => l.trim()).slice(0, 8).join('\n').slice(0, 900), where: p.path });
    }
  }
  hits.sort((x, y) => y.score - x.score);
  const top = hits.slice(0, Number(a.max) || 5);
  if (!top.length) return { ok: true, code: 0, text: 'docs: nothing found for "' + words.join(' ') + '". Try one word, or docs --list.', data: { hits: [] } };
  return { ok: true, code: 0, text: 'docs: ' + plural(hits.length, 'hit') + ' for "' + words.join(' ') + '" (best ' + top.length + ')\n\n' + top.map((h) => h.text).join('\n\n'), data: { hits: top } };
}

// ---- link ----

export async function cmdLink(env, a) {
  if (!a.path) throw new KitError('link needs a game: link FILE or link DIR');
  const project = loadProject(a.path, env.root);
  const Share = await env.page.sharer();
  const files = { ...project.files };
  if (project.entry !== 'main.ember') { files['main.ember'] = files[project.entry]; delete files[project.entry]; }
  const problem = Share.nameProblem({ files });
  if (problem) return { ok: false, code: 1, text: 'link: ' + problem + '.', data: { ok: false } };
  const deflate = async (bytes) => zlib.deflateRawSync(Buffer.from(bytes));
  const r = await Share.encode({ title: project.title, files }, deflate);
  if (r.tooBig || !r.fragment) return { ok: false, code: 1, text: 'link: the game is too large for a link (over ' + fmtInt(Share.MAX_JSON_BYTES) + ' bytes of source).', data: { ok: false } };
  const base = env.site.base.replace(/index\.html$/, '');
  const url = (env.site.base === DEFAULT_SITE ? Share.SITE : base) + r.fragment;
  const tier = Share.tier(url.length);
  if (tier === 'big' || url.length > Share.READ_FRAGMENT_MAX) return { ok: false, code: 1, text: 'link: the link would be ' + fmtInt(url.length) + ' characters, too long for the web app to open. Share the .ember file instead (Share menu, "Open a file").', data: { ok: false, chars: url.length } };
  const note = tier === 'long' ? ' (long: fine to open, but some chat apps cut it; the web app also opens the .ember file)' : '';
  const local = env.site.base === DEFAULT_SITE ? '' : '\nThis link opens on ' + env.site.base + ' (the site this kit was set up with), not on the public site. Say so when you hand it over.';
  return { ok: true, code: 0, text: 'link: opens "' + Share.cleanTitle(project.title) + '" in the web app (' + fmtInt(url.length) + ' characters)' + note + '\n' + url + local, data: { url, chars: url.length, tier } };
}

// ---- version / update ----

export async function cmdVersion(env) {
  const lines = ['ember-kit ' + KIT_VERSION + ' (Node ' + process.version + ')', 'site: ' + env.site.base];
  let engine = 'not fetched yet';
  try {
    const m = await env.site.manifest();
    const e = m.files['ember_console.js'];
    const g = await env.engine.load();
    const M = await g({ print() {}, printErr() {} });
    engine = (env.engine.kind === 'ember_console_js.js' ? 'plain JavaScript build' : 'WebAssembly build') + ', sha ' + (e ? e.sha256.slice(0, 10) : '?') + ', ' + (typeof M._ec_watch === 'function' ? 'can read game values' : 'cannot read game values (old)');
    lines.push('manifest: kit ' + (m.kit || '?') + (env.site.usedCache ? ' (from the cache)' : ''));
  } catch (e) { engine = 'unavailable: ' + (e && e.message || e); }
  lines.push('engine: ' + engine, 'cache: ' + env.site.dir);
  return { ok: true, code: 0, text: lines.join('\n'), data: { kit: KIT_VERSION, site: env.site.base } };
}

export async function cmdUpdate(env, a = {}) {
  const m = await env.site.manifest({ refresh: true });
  const names = Object.keys(m.files);
  let got = 0;
  for (const rel of names) { const p = path.join(env.site.dir, ...rel.split('/')); const had = fs.existsSync(p) && sha256(fs.readFileSync(p)) === m.files[rel].sha256; if (!had) got++; await env.site.file(rel); }
  const lines = ['update: ' + plural(names.length, 'file') + ' checked, ' + got + ' downloaded'];
  const projectDir = path.resolve(a.dir || '.');
  const installed = readInstalled(projectDir);
  if (installed) {
    const changes = refreshInstalled(env, projectDir, installed, m);
    lines.push(...(await changes));
  } else lines.push('(not a project made by init: the kit file here is unchanged)');
  return { ok: true, code: 0, text: lines.join('\n'), data: { downloaded: got } };
}

function readInstalled(dir) { try { return JSON.parse(fs.readFileSync(path.join(dir, '.ember-kit', 'installed.json'), 'utf8')); } catch { return null; } }

async function refreshInstalled(env, dir, installed, manifest) {
  const lines = [];
  for (const [rel, oldSha] of Object.entries(installed.files || {})) {
    const src = rel === 'ember-kit.mjs' ? 'agent/ember-kit.mjs' : installed.sources && installed.sources[rel];
    if (!src || !manifest.files[src]) continue;
    const target = path.join(dir, ...rel.split('/'));
    const now = fs.existsSync(target) ? sha256(fs.readFileSync(target)) : null;
    const want = manifest.files[src].sha256;
    if (now === want) continue;
    if (now !== null && now !== oldSha) { lines.push('kept ' + rel + ' (you changed it)'); continue; }
    writeFileAtomic(target, await env.site.read(src));
    installed.files[rel] = want;
    lines.push('updated ' + rel);
  }
  writeFileAtomic(path.join(dir, '.ember-kit', 'installed.json'), JSON.stringify(installed, null, 2) + '\n');
  return lines.length ? lines : ['the project files are current'];
}

// ---- init ----

const GAME_TEMPLATE = `// @cart.title: First Game
// @cart.author: you
// @cart.version: 1.0.0
// @cart.shell: pocket

// A tiny playable game: move the dot with the D-pad, catch the lamp with A to score. Replace it with your own idea.
global px: i64 = 76;
global py: i64 = 70;
global lx: i64 = 120;
global ly: i64 = 40;
global score: i64 = 0;

@entry
fn boot() -> i64 {
    seed(7);
    return 1;
}

@on_tick
fn tick() {
    if (btn(0)) { px -= 2; }   // buttons: 0 left 1 right 2 up 3 down 4 a 5 b 6 start 7 select
    if (btn(1)) { px += 2; }
    if (btn(2)) { py -= 2; }
    if (btn(3)) { py += 2; }
    px = clamp_i64(px, 2, 150);
    py = clamp_i64(py, 14, 134);
    if (btnp(4) && abs_i64(px - lx) < 10 && abs_i64(py - ly) < 10) {
        score += 1;
        lx = 8 + rnd(140);
        ly = 20 + rnd(110);
        beep(880, 80);
    }
    cls(1);
    color(10);
    rect(lx, ly, 8, 8);
    color(15);
    rect(px, py, 6, 6);
    cursor(4, 4);
    textscale(1);
    color(15);
    text("SCORE ");
    num(score);
}
`;

const TEST_TEMPLATE = `// Run with: node ember-kit.mjs test
// Each test gets a fresh game: hold(keys, ticks), press(key), wait(ticks), get(name), shot(name), pixel(x, y), until(fn, max).
export const tests = {
  'the game starts with score 0': async (game, expect) => {
    game.wait(5);
    expect(game.get('score')).toBe(0);
  },
  'the dot moves right when right is held': async (game, expect) => {
    const before = game.get('px');
    game.hold('right', 10);
    expect(game.get('px')).toBeGreaterThan(before);
    game.shot('moved');
  },
};
`;

const AGENTS_TEMPLATE = `# Making Ember Pocket games here

This folder is set up to make games for the Ember Pocket (a 160 x 144 retro console, played at https://ember.segfault.site/).
Use the ember-game-maker skill. Everything runs through one file, \`ember-kit.mjs\`:

- \`node ember-kit.mjs check game\` - compile; problems as file:line:col
- \`node ember-kit.mjs play game --keys "right 30, a 2" --shots 0,60,120 --sheet .ember-kit/sheet.png\` - play and take pictures (look at them)
- \`node ember-kit.mjs test\` - run tests/*.test.mjs
- \`node ember-kit.mjs soak game\` - many random players; finds faults
- \`node ember-kit.mjs docs "words"\` - search the guide and the natives
- \`node ember-kit.mjs link game\` - the address that opens the game in the web app (give it to the person)

The game lives in game/main.ember (more files: game/*.ember with import "name.ember";). The same tools are an MCP server
named "ember" when your agent supports it.
`;

const PERMISSIONS_NOTE = 'To stop your agent asking each time you can allow the kit in .claude/settings.json: {"permissions":{"allow":["mcp__ember__*","Bash(node ember-kit.mjs *)"]}} (init does not write this).';

function mergeJsonConfig(file, serverName, entry, report, rel) {
  let obj = {};
  if (fs.existsSync(file)) {
    const text = fs.readFileSync(file, 'utf8');
    if (text.trim()) {
      try { obj = JSON.parse(text); } catch { report.push({ file: rel, how: 'left alone', why: 'it is not valid JSON; add the "' + serverName + '" server yourself: ' + JSON.stringify(entry) }); return; }
      if (!obj || typeof obj !== 'object' || Array.isArray(obj)) { report.push({ file: rel, how: 'left alone', why: 'it is not a JSON object' }); return; }
    }
    if (obj.mcpServers && obj.mcpServers[serverName]) { report.push({ file: rel, how: 'kept', why: 'it already has a "' + serverName + '" server' }); return; }
    if (obj.mcpServers && typeof obj.mcpServers !== 'object') { report.push({ file: rel, how: 'left alone', why: 'mcpServers is not an object' }); return; }
    obj.mcpServers = { ...(obj.mcpServers || {}), [serverName]: entry };
    writeFileAtomic(file, JSON.stringify(obj, null, 2) + '\n');
    report.push({ file: rel, how: 'merged', why: 'added the "' + serverName + '" server, other entries kept' });
    return;
  }
  writeFileAtomic(file, JSON.stringify({ mcpServers: { [serverName]: entry } }, null, 2) + '\n');
  report.push({ file: rel, how: 'wrote' });
}

export async function cmdInit(env, a) {
  const dir = path.resolve(a.dir || '.');
  fs.mkdirSync(dir, { recursive: true });
  const report = [];
  const installed = { kit: KIT_VERSION, files: {}, sources: {} };
  const put = (rel, data, source = null) => {
    const f = path.join(dir, ...rel.split('/'));
    if (fs.existsSync(f)) { report.push({ file: rel, how: 'kept', why: 'it already exists' }); return false; }
    writeFileAtomic(f, data);
    installed.files[rel] = sha256(Buffer.from(data));
    if (source) installed.sources[rel] = source;
    report.push({ file: rel, how: 'wrote' });
    return true;
  };
  const m = await env.site.manifest();
  // the kit itself, when init is run from somewhere else than the project folder
  const here = path.join(dir, 'ember-kit.mjs');
  if (!fs.existsSync(here)) put('ember-kit.mjs', fs.readFileSync(SELF), 'agent/ember-kit.mjs');
  else if (path.resolve(SELF) !== here) report.push({ file: 'ember-kit.mjs', how: 'kept', why: 'it already exists' });
  else { installed.files['ember-kit.mjs'] = sha256(fs.readFileSync(here)); installed.sources['ember-kit.mjs'] = 'agent/ember-kit.mjs'; }
  put('game/main.ember', GAME_TEMPLATE);
  put('tests/first.test.mjs', TEST_TEMPLATE);
  const skills = new Set((await env.site.files('agent/skills/')).map((k) => k.split('/')[2]));
  for (const rel of await env.site.files('agent/skills/')) {
    const tail = rel.slice('agent/skills/'.length);
    const data = await env.site.read(rel);
    put('.claude/skills/' + tail, data, rel);
    put('.agents/skills/' + tail, data, rel);
  }
  const siteEnv = env.site.base === DEFAULT_SITE ? {} : { EMBER_SITE: env.site.base };
  mergeJsonConfig(path.join(dir, '.mcp.json'), 'ember', { type: 'stdio', command: 'node', args: ['${CLAUDE_PROJECT_DIR:-.}/ember-kit.mjs', 'mcp'], env: siteEnv }, report, '.mcp.json');
  mergeJsonConfig(path.join(dir, '.agents', 'mcp_config.json'), 'ember', { command: 'node', args: [path.join(dir, 'ember-kit.mjs'), 'mcp'], env: siteEnv }, report, '.agents/mcp_config.json');
  // Antigravity's own docs name its MCP settings in a plugin (plugins/NAME/mcp_config.json); its website docs also name .agents/mcp_config.json.
  // Both are written: the servers are the same one, and /mcp in Antigravity shows which it read.
  put('.agents/plugins/ember-pocket/plugin.json', JSON.stringify({ name: 'ember-pocket', homepage: 'https://ember.segfault.site/agent/' }, null, 2) + '\n');
  mergeJsonConfig(path.join(dir, '.agents', 'plugins', 'ember-pocket', 'mcp_config.json'), 'ember', { command: 'node', args: [path.join(dir, 'ember-kit.mjs'), 'mcp'], env: siteEnv }, report, '.agents/plugins/ember-pocket/mcp_config.json');
  put('AGENTS.md', AGENTS_TEMPLATE);
  put('CLAUDE.md', '@AGENTS.md\n');
  put('.ember-kit/.gitignore', '*\n');
  if (env.site.base !== DEFAULT_SITE) installed.site = env.site.base;   // a site other than the official one is remembered, so the next command in this folder uses it too
  writeFileAtomic(path.join(dir, '.ember-kit', 'installed.json'), JSON.stringify(mergeInstalled(dir, installed), null, 2) + '\n');
  const lines = ['init ' + displayPath(dir) + ': ' + report.filter((r) => r.how === 'wrote' || r.how === 'merged').length + ' written, ' + report.filter((r) => r.how === 'kept' || r.how === 'left alone').length + ' kept or left alone (nothing is ever overwritten)'];
  for (const r of report) if (r.how !== 'wrote' || !/^\.(claude|agents)\/skills\//.test(r.file)) lines.push('  ' + r.how.padEnd(10) + ' ' + r.file + (r.why ? ' - ' + r.why : ''));
  const sk = report.filter((r) => /^\.(claude|agents)\/skills\//.test(r.file) && r.how === 'wrote').length;
  if (sk) lines.push('  wrote      ' + sk + ' skill files (' + [...skills].join(', ') + ') in .claude/skills and .agents/skills');
  lines.push(PERMISSIONS_NOTE, 'Next: open your agent (Claude Code or Antigravity) in this folder and say what game you want. Try: node ember-kit.mjs play game --keys "right 30" --shots 0,30');
  return { ok: true, code: 0, text: lines.join('\n'), data: { report, skills: [...skills], kit: m.kit } };
}

function mergeInstalled(dir, fresh) {
  const old = readInstalled(dir);
  if (!old) return fresh;
  return { kit: fresh.kit, site: fresh.site || old.site, files: { ...old.files, ...fresh.files }, sources: { ...old.sources, ...fresh.sources } };
}

// ---------------------------------------------------------------------------------------------------------------------
// MCP: the same commands as a server on stdio (JSON-RPC 2.0, one message per line)
// ---------------------------------------------------------------------------------------------------------------------

const MCP_VERSIONS = ['2025-11-25', '2025-06-18', '2025-03-26', '2024-11-05'];

const MCP_INSTRUCTIONS = `Tools to make, run and test games for the Ember Pocket, a 160 x 144 retro console with its own language (.ember files, played at https://ember.segfault.site/). Use them for any game-making request.
Way of working: write a small game in game/main.ember, ember_check it, ember_play it with keys and LOOK at the picture it returns, fix, write tests in tests/*.test.mjs and run ember_test, run ember_soak for random players, then give the person the ember_link address. Use ember_docs before guessing a function name.
Rules of the language that matter most: no strings or f-strings (draw numbers with num()); no 'auto'; array globals are written 'global a: i64[8];' (no initializer); every function ends with its own braces and statements end with ';'. Fixed screen 160 x 144, 16 colours, 60 ticks a second, a tick must stay well under its budget.
Paths are relative to the project folder; nothing outside it can be read or written. Results are short on purpose: the first line says if it worked.`;

const MCP_TOOLS = [
  { name: 'ember_check', description: 'Compile an Ember Pocket game (.ember) and list problems as file:line:col message. Use after every edit.',
    inputSchema: { type: 'object', properties: { path: { type: 'string', description: 'A .ember file or a folder (default game).' } }, additionalProperties: false } },
  { name: 'ember_play', description: 'Play an Ember Pocket game headless with a key script and return pictures (screenshots), cost against the tick budget, trace lines, faults with file and line. Keys: "right 30, right+a 4, wait 20, (left 5, a 2) x3" (buttons up down left right a b x y l r start select).',
    inputSchema: { type: 'object', properties: {
      path: { type: 'string', description: 'A .ember file or folder (default game).' },
      keys: { type: 'string', description: 'The key script. Empty means no buttons.' },
      ticks: { type: 'integer', description: 'How many ticks (60 per second). Default: the length of the keys, or 60.' },
      seed: { type: 'integer', description: 'Random seed (default 42). Same seed and keys give the same result.' },
      shots: { type: 'string', description: 'Ticks to photograph: "0,60,120" or "every:30" or "last" (default last). Several make one contact sheet.' },
      watch: { type: 'string', description: 'Comma list of game globals to read at each shot: "score,lives,grid[3]".' },
      pictures: { type: 'string', enum: ['sheet', 'none'], description: 'Send the picture back (default) or only files.' } }, additionalProperties: false } },
  { name: 'ember_test', description: 'Run the game tests (tests/*.test.mjs) of the project; each test plays the game and checks values and pictures.',
    inputSchema: { type: 'object', properties: { files: { type: 'array', items: { type: 'string' }, description: 'Test files (default all in tests/).' } }, additionalProperties: false } },
  { name: 'ember_soak', description: 'Run many repeatable random players against the game to find faults, ticks over the budget and frozen pictures; each finding comes with the keys that repeat it.',
    inputSchema: { type: 'object', properties: { path: { type: 'string' }, runs: { type: 'integer', description: 'Default 20.' }, ticks: { type: 'integer', description: 'Per run, default 3600 (one minute).' }, seed: { type: 'integer' } }, additionalProperties: false } },
  { name: 'ember_docs', description: 'Search the Ember Pocket guide and the console functions (natives) with their signatures. Use words like "spr_fit", "sound", "save".',
    inputSchema: { type: 'object', properties: { query: { type: 'string' } }, required: ['query'], additionalProperties: false } },
  { name: 'ember_link', description: 'Make the web address that opens the game in the Ember Pocket web app, to give to the person.',
    inputSchema: { type: 'object', properties: { path: { type: 'string' } }, additionalProperties: false } },
];

function defaultTarget(root, p) {
  if (p) return p;
  for (const c of ['game', '.']) { try { loadProject(c, root); return c; } catch { /* next */ } }
  return 'game';
}

/** Runs one MCP tool; returns { content, isError }. */
export async function mcpCall(env, name, args) {
  args = args && typeof args === 'object' ? args : {};
  let r;
  switch (name) {
    case 'ember_check': r = await cmdCheck(env, { path: defaultTarget(env.root, args.path) }); break;
    case 'ember_play': r = await cmdPlay(env, { path: defaultTarget(env.root, args.path), keys: args.keys, ticks: args.ticks, seed: args.seed, shots: args.shots, watch: args.watch }); break;
    case 'ember_test': r = await cmdTest(env, { files: Array.isArray(args.files) ? args.files : [], seed: args.seed }); break;
    case 'ember_soak': r = await cmdSoak(env, { path: defaultTarget(env.root, args.path), runs: args.runs === undefined ? 20 : args.runs, ticks: args.ticks, seed: args.seed }); break;
    case 'ember_docs': r = await cmdDocs(env, { query: args.query }); break;
    case 'ember_link': r = await cmdLink(env, { path: defaultTarget(env.root, args.path) }); break;
    default: return null;
  }
  const content = [{ type: 'text', text: r.text }];
  if (r.images && args.pictures !== 'none') for (const f of r.images) content.push({ type: 'image', data: fs.readFileSync(f).toString('base64'), mimeType: 'image/png' });
  return { content, isError: !r.ok };
}

export async function runMcp(env, { input = process.stdin, output = process.stdout } = {}) {
  const send = (obj) => output.write(JSON.stringify(obj) + '\n');
  const fail = (id, code, message) => send({ jsonrpc: '2.0', id: id === undefined ? null : id, error: { code, message } });
  let negotiated = null;
  const handle = async (msg) => {
    if (!msg || typeof msg !== 'object' || msg.jsonrpc !== '2.0' || typeof msg.method !== 'string') { if (msg && msg.id !== undefined) fail(msg.id, -32600, 'Invalid Request'); else fail(null, -32600, 'Invalid Request'); return; }
    const isRequest = msg.id !== undefined && msg.id !== null;
    if (!isRequest) return;   // a notification (initialized, cancelled, ...): no answer
    try {
      switch (msg.method) {
        case 'initialize': {
          const asked = msg.params && msg.params.protocolVersion;
          negotiated = MCP_VERSIONS.includes(asked) ? asked : MCP_VERSIONS[0];
          return send({ jsonrpc: '2.0', id: msg.id, result: { protocolVersion: negotiated, capabilities: { tools: { listChanged: false } }, serverInfo: { name: 'ember', title: 'Ember Pocket game kit', version: KIT_VERSION }, instructions: MCP_INSTRUCTIONS } });
        }
        case 'ping': return send({ jsonrpc: '2.0', id: msg.id, result: {} });
        case 'tools/list': return send({ jsonrpc: '2.0', id: msg.id, result: { tools: MCP_TOOLS } });
        case 'tools/call': {
          const p = msg.params || {};
          if (!MCP_TOOLS.some((t) => t.name === p.name)) return fail(msg.id, -32602, 'Unknown tool: ' + p.name);
          try {
            const r = await mcpCall(env, p.name, p.arguments);
            return send({ jsonrpc: '2.0', id: msg.id, result: r });
          } catch (e) {
            if (e instanceof KitError) return send({ jsonrpc: '2.0', id: msg.id, result: { content: [{ type: 'text', text: e.message }], isError: true } });
            throw e;
          }
        }
        default: return fail(msg.id, -32601, 'Method not found: ' + msg.method);
      }
    } catch (e) { return fail(msg.id, -32603, 'Internal error: ' + (e && e.message || e)); }
  };
  let buffer = '';
  let chain = Promise.resolve();
  const onLine = (line) => {
    if (!line.trim()) return;
    let msg;
    try { msg = JSON.parse(line); } catch { fail(null, -32700, 'Parse error'); return; }
    chain = chain.then(async () => { if (Array.isArray(msg)) { for (const m of msg) await handle(m); } else await handle(msg); });
  };
  input.setEncoding('utf8');
  input.on('data', (chunk) => {
    buffer += chunk;
    let i;
    while ((i = buffer.indexOf('\n')) >= 0) { onLine(buffer.slice(0, i)); buffer = buffer.slice(i + 1); }
  });
  await new Promise((resolve) => input.on('end', () => { if (buffer.trim()) onLine(buffer); chain.then(resolve); }));
}

// ---------------------------------------------------------------------------------------------------------------------
// Command line
// ---------------------------------------------------------------------------------------------------------------------

const HELP = `ember-kit ${KIT_VERSION} - make and test Ember Pocket games from a coding agent

  node ember-kit.mjs init [DIR]               set up a project: game, test, skills and settings for Claude Code and Antigravity
  node ember-kit.mjs check FILE|DIR           compile; problems as file:line:col message
  node ember-kit.mjs play FILE|DIR [--keys "right 30, a 2"] [--ticks N] [--seed N] [--shots 0,60|every:30|last]
                          [--sheet out.png] [--watch "score,grid[3]"] [--saves DIR]
  node ember-kit.mjs test [FILES]             run tests/*.test.mjs
  node ember-kit.mjs soak FILE|DIR [--runs 50] [--ticks 3600] [--seed 1]
  node ember-kit.mjs docs [WORDS] [--list]    search the guide and the console functions
  node ember-kit.mjs link FILE|DIR            the address that opens the game in the web app
  node ember-kit.mjs mcp                      the same tools as an MCP server on stdio
  node ember-kit.mjs update | version | help

Options for every command: --json (machine output), --site URL (or EMBER_SITE), --offline (use only the cache), --out DIR
(pictures, default .ember-kit/out), --root DIR (refuse any path outside DIR).
Exit codes: 0 good, 1 the game failed, 2 wrong use, 3 the site or cache is not available.`;

const VALUE_FLAGS = new Set(['keys', 'ticks', 'seed', 'shots', 'sheet', 'watch', 'saves', 'runs', 'site', 'out', 'root', 'max']);
const BOOL_FLAGS = new Set(['json', 'offline', 'list', 'help']);

export function parseArgs(argv) {
  const flags = {}, pos = [];
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a.startsWith('--')) {
      const eq = a.indexOf('=');
      const name = eq > 0 ? a.slice(2, eq) : a.slice(2);
      if (BOOL_FLAGS.has(name)) flags[name] = true;
      else if (VALUE_FLAGS.has(name)) {
        const v = eq > 0 ? a.slice(eq + 1) : argv[++i];
        if (v === undefined) throw new KitError('--' + name + ' needs a value.');
        flags[name] = v;
      } else throw new KitError('Unknown option --' + name + '. Run: node ember-kit.mjs help');
    } else pos.push(a);
  }
  return { flags, pos };
}

export async function main(argv, io = { out: (s) => process.stdout.write(s), err: (s) => process.stderr.write(s) }) {
  let cmd = argv[0];
  try {
    if (!cmd || cmd === 'help' || cmd === '--help' || cmd === '-h') { io.out(HELP + '\n'); return cmd ? 0 : 2; }
    if (Number(process.versions.node.split('.')[0]) < 18) throw new KitError('Node 18 or newer is needed (this is ' + process.version + ').');
    const { flags, pos } = parseArgs(argv.slice(1));
    if (flags.help) { io.out(HELP + '\n'); return 0; }
    const quiet = flags.json || cmd === 'mcp';
    const env = makeEnv({ siteUrl: flags.site, offline: !!flags.offline, say: (t) => { if (!quiet) io.err('[ember-kit] ' + t + '\n'); }, root: flags.root ? path.resolve(flags.root) : null, outDir: flags.out });
    if (cmd === 'mcp') {
      // the project folder is the root, nothing outside it is read or written; stdout carries protocol only
      env.root = fs.realpathSync(process.env.CLAUDE_PROJECT_DIR || process.cwd());
      process.chdir(env.root);
      env.say = (t) => io.err('[ember-kit] ' + t + '\n');
      env.site.say = env.say;
      console.log = (...a) => io.err(a.join(' ') + '\n');
      await runMcp(env);
      return 0;
    }
    let r;
    switch (cmd) {
      case 'init': r = await cmdInit(env, { dir: pos[0] }); break;
      case 'check': r = await cmdCheck(env, { path: pos[0] }); break;
      case 'play': r = await cmdPlay(env, { path: pos[0], keys: flags.keys, ticks: flags.ticks, seed: flags.seed, shots: flags.shots, sheet: flags.sheet, watch: flags.watch, saves: flags.saves }); break;
      case 'test': r = await cmdTest(env, { files: pos, seed: flags.seed }); break;
      case 'soak': r = await cmdSoak(env, { path: pos[0], runs: flags.runs, ticks: flags.ticks, seed: flags.seed }); break;
      case 'docs': r = await cmdDocs(env, { query: pos.join(' '), list: flags.list, max: flags.max }); break;
      case 'link': r = await cmdLink(env, { path: pos[0] }); break;
      case 'update': r = await cmdUpdate(env, { dir: pos[0] }); break;
      case 'version': case '--version': case '-v': r = await cmdVersion(env); break;
      default: throw new KitError('Unknown command "' + cmd + '". Run: node ember-kit.mjs help');
    }
    if (flags.json) io.out(JSON.stringify({ ok: r.ok, code: r.code, text: r.text, ...r.data }, (k, v) => (typeof v === 'bigint' ? String(v) : v), 2) + '\n');
    else io.out(r.text + '\n');
    return r.code;
  } catch (e) {
    if (e instanceof KitError) { io.err('ember-kit: ' + e.message + '\n'); return e.code; }
    io.err('ember-kit: unexpected problem (a bug in the kit, please report it): ' + (e && e.stack || e) + '\n');
    return 70;
  }
}

if (process.argv[1] && path.resolve(process.argv[1]) === SELF) {
  main(process.argv.slice(2)).then((code) => { process.exitCode = code; });
}

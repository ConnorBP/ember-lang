// scenes.mjs - scenes for the stand-in run: draw lists that use every command, and a busy one of about 200 moving things. No Node names here.
import { DrawList } from './fake_run.mjs';

// a 8 x 8 sprite from text rows (0-f = the console's palette, . = clear); the stand-in's palette is a few colours of its own
const PAL = [0x000000ff, 0x1d2b53ff, 0x7e2553ff, 0x008751ff, 0xab5236ff, 0x5f574fff, 0xc2c3c7ff, 0xfff1e8ff, 0xff004dff, 0xffa300ff, 0xffec27ff, 0x00e436ff, 0x29adffff, 0x83769cff, 0xff77a8ff, 0xffccaaff];
export function spriteFromRows(rows) {
  const h = rows.length, w = rows[0].length, px = new Uint8Array(w * h * 4);
  rows.forEach((row, y) => [...row].forEach((ch, x) => {
    if (ch === '.') return;
    const c = PAL[parseInt(ch, 16)], o = (y * w + x) * 4;
    px[o] = c >>> 24; px[o + 1] = (c >>> 16) & 255; px[o + 2] = (c >>> 8) & 255; px[o + 3] = c & 255;
  }));
  return { width: w, height: h, pixels: px };
}
export const SHIP = spriteFromRows(['...77...', '..7ff7..', '..7ff7..', '.7cffc7.', '.7cccc7.', '77c88c77', '7..88..7', '...99...']);
export const COIN = spriteFromRows(['..aaaa..', '.a9999a.', 'a99aa99a', 'a9a99a9a', 'a9a99a9a', 'a99aa99a', '.a9999a.', '..aaaa..']);
export const STAND_IN_SPRITES = [{ id: 1, ...SHIP, name: null }, { id: 2, ...COIN, name: null }];

// every command once, in a 320 x 180 view
export function everything(l, ctx) {
  l.clear(0x14182cff);
  for (let y = -90; y < 90; y += 16) for (let x = -160; x < 160; x += 16) l.rect(x, y, 15, 15, ((x + y) / 16) & 1 ? 0x1e2440ff : 0x232a4cff);
  l.rect(-150, -80, 60, 30, 0xe04040ff).frame(-150, -80, 60, 30, 3, 0xffffffff);
  l.disc(-60, -60, 14, 0x40c0e0ff).ring(-60, -60, 22, 3, 0xffffffff);
  l.line(-30, -80, 40, -50, 1, 0xffff00ff).line(-30, -70, 40, -40, 4, 0xff80ffff).line(-30, -60, 40, -30, 8, 0x80ff80ff);
  for (let i = 0; i < 8; i++) l.sprite(1, -120 + i * 30, 10, 3, 3, i * Math.PI / 4, 0xffffffff, 0);
  l.sprite(2, 100, -60, 4, 4).sprite(2, 130, -60, 4, 4, 0, 0xff8080ff, 1).sprite(2, 100, -30, 4, 4, 0, 0x80ff80ff, 2).sprite(2, 130, -30, 2.5, 2.5, 0.3);
  l.text(-150, 50, 2, 0xffffffff, 'EMBER WINDOW 0123456789');
  l.text(-150, 64, 1, 0xffc040ff, 'abc XYZ !?#%&()+-=<>:;,./ small text 1x');
  l.clip(40, 30, 60, 40).rect(30, 20, 100, 100, 0x40ff80ff).text(45, 40, 3, 0x000000ff, 'CLIP').noclip();
  l.disc(120, 70, 3, 0xffffffff);
}

// about 200 moving things: discs, sprites and a score; positions follow the step and alpha (fixed numbers, nothing random)
export function busy(l, ctx) {
  const t = ctx.step + ctx.alpha / 255, w = ctx.viewWidth, h = ctx.viewHeight;
  l.clear(0x10141cff);
  for (let x = -w / 2; x < w / 2; x += 20) l.line(x, -h / 2, x, h / 2, 1, 0x1a2230ff);
  for (let y = -h / 2; y < h / 2; y += 20) l.line(-w / 2, y, w / 2, y, 1, 0x1a2230ff);
  for (let i = 0; i < 200; i++) {
    const a = i * 2.399963 + t * (0.01 + (i % 7) * 0.002), r = 20 + (i * 37) % Math.min(w, h) * 0.45;
    const x = Math.cos(a) * r * (w / h > 1 ? 1.4 : 1), y = Math.sin(a) * r;
    if (i % 3 === 0) l.sprite(1 + (i % 2), x, y, 2, 2, a); else if (i % 3 === 1) l.disc(x, y, 3 + (i % 4), 0x40c0e0ff - (i % 5) * 0x08080800); else l.rect(x - 2, y - 2, 4, 4, 0xe0a040ff);
  }
  l.text(-w / 2 + 6, -h / 2 + 6, 2, 0xffffffff, 'SCORE ' + String(1000 + ctx.step).padStart(6, '0'));
}

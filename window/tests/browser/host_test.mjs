// The host with real events (Chromium through CDP: Input.dispatch*, so that default actions exist to be kept away) and the test's own clock: T4 and T5 in the
// browser, keys kept from and left to the browser, a hidden tab, a lost WebGL context, the cap of 5 steps, finish, errors. The stand-in run notes every
// record it is given (run.inputsSeen), so what the page did is read from there.
import { sleep } from './lib.mjs';
import { mouseProblems } from '../host/view_test.mjs';
import { toLogical, viewBox } from '../../host/view.mjs';

const KEY = { KeyW: ['KeyW', 'w', 87], KeyA: ['KeyA', 'a', 65], ArrowUp: ['ArrowUp', 'ArrowUp', 38], Space: ['Space', ' ', 32], Tab: ['Tab', 'Tab', 9], KeyD: ['KeyD', 'd', 68] };
const down = (s, name, modifiers = 0) => s.key('rawKeyDown', KEY[name][0], KEY[name][1], KEY[name][2], { modifiers });
const up = (s, name, modifiers = 0) => s.key('keyUp', KEY[name][0], KEY[name][1], KEY[name][2], { modifiers });
const frame = (s, n = 1) => s.ev(`T.advance(1000 / 60, ${n})`);                       // a frame that plays one step
const last = (s) => s.ev('(() => { const r = T.run.inputsSeen; return r[r.length - 1] || null; })()');
const keysOf = (rec) => (rec ? rec.keys : []);
const mount = async (s, config = {}) => { await s.ev(`T.mount(${JSON.stringify({ manual: true, scene: 'everything', ...config })})`); await s.ev('T.advance(0)'); };
const focus = async (s) => { await s.ev('T.canvas.blur(); T.focus.length = 0; T.canvas.focus()'); await s.waitFor('document.activeElement === T.canvas'); };

// the expected 1/8 units of a point, from first principles (not through viewBox/toLogical)
const expectedMouse = (view, W, H, x, y) => {
  const scale = Math.min(W / view.width, H / view.height), cx = W / 2, cy = H / 2;
  const clampTo = (v, m) => Math.max(-m, Math.min(m, v));
  const mx = view.mode === 1 ? 32767 : 4 * view.width, my = view.mode === 1 ? 32767 : 4 * view.height;
  return { x: clampTo(Math.round((x - cx) / scale * 8), mx), y: clampTo(Math.round((y - cy) / scale * 8), my) };
};

export async function hostTests(s, t) {
  // ---- T4: real mouse events at corners, middle, borders; window sizes and pixel ratios; fit and expand
  for (const [W, H, ratio, view] of [[400, 300, 1, { width: 160, height: 90, mode: 0 }], [1000, 500, 2, { width: 160, height: 90, mode: 0 }], [320, 240, 1.5, { width: 160, height: 90, mode: 1 }], [900, 300, 1, { width: 64, height: 64, mode: 0 }]]) {
    await s.size(W, H, ratio);
    await mount(s, { view });
    await focus(s);
    const box = viewBox(view, W, H);
    const pts = [[W / 2, H / 2], [box.left + 1, box.top + 1], [box.left + box.width - 1, box.top + box.height - 1], [box.left + 1, box.top + box.height - 1], [box.left + box.width - 1, box.top + 1], [1, 1], [W - 1, H - 1], [W / 2 + 0.5, H / 2 + 0.5], [Math.max(0, box.left - 5), H / 2], [Math.min(W - 1, box.left + box.width + 5), H / 2]];
    const bad = [], shifted = [];
    for (const [x, y] of pts) {
      await s.mouse('mouseMoved', x, y);
      await frame(s, 2);
      const rec = await last(s);
      const want = expectedMouse(view, W, H, x, y), wantInside = toLogical(view, box, x, y).inside;
      if (!rec || rec.x !== want.x || rec.y !== want.y || ((rec.flags & 1) === 1) !== wantInside) bad.push(`(${x}, ${y}) in ${W}x${H} ratio ${ratio}: ${JSON.stringify(rec && [rec.x, rec.y, rec.flags])} instead of ${JSON.stringify([want.x, want.y, wantInside])}`);
      const w2 = expectedMouse(view, W, H, x + 0.5, y);
      if (rec && (rec.x !== w2.x || rec.y !== w2.y)) shifted.push('differs');
    }
    t.eq(bad.slice(0, 4), [], `T4 real mouse events, ${W}x${H}, pixel ratio ${ratio}, ${view.mode ? 'expand' : 'fit'}: corners, middle, borders`);
    t.control(shifted, `T4 real mouse events, ${W}x${H}: a mouse moved by half a pixel would be found`);
  }
  await s.size(800, 450, 1);

  // ---- T5: a tap shorter than a step; the focus lost; Ctrl + W; the keys kept from the browser
  await mount(s, { view: { width: 160, height: 90, mode: 0 } });
  await focus(s);
  await down(s, 'KeyW'); await up(s, 'KeyW');
  await frame(s);
  const tap = await last(s), after = (await frame(s), await last(s));
  t.ok(keysOf(tap).includes(26), 'T5 a tap on W between two steps is in the next record');
  t.ok(keysOf(after).length === 0, 'T5 and only in that one');
  await down(s, 'KeyA'); await s.mouse('mouseMoved', 400, 225); await s.mouse('mousePressed', 400, 225, { button: 'left', buttons: 1, clickCount: 1 });
  await frame(s, 2);
  const held = await last(s);
  t.ok(keysOf(held).includes(4) && (held.buttons & 1) === 1 && (held.flags & 2) === 2, 'T5 a held key and a held button are in the record, with the focus bit');
  await s.ev('T.canvas.blur()'); await s.waitFor('document.activeElement !== T.canvas');
  await frame(s, 2);
  const lost = await last(s);
  t.ok(keysOf(lost).length === 0 && lost.buttons === 0 && (lost.flags & 2) === 0 && lost.wheel === 0, 'T5 focus lost: nothing held, buttons 0, the focus bit 0', JSON.stringify(lost));
  t.eq(await s.ev('T.focus.slice()'), [true, false], 'onFocus told: gained, lost');
  await up(s, 'KeyA'); await s.mouse('mouseReleased', 400, 225, { button: 'left', buttons: 0, clickCount: 1 });
  await focus(s);
  await frame(s);
  t.ok(keysOf(await last(s)).length === 0, 'T5 a key released while the focus was away is not held when it comes back');
  // the keys
  await s.ev('T.events.length = 0');
  await down(s, 'KeyD', 2); await up(s, 'KeyD', 2); await frame(s);                       // Ctrl + D (Ctrl + W would close the page of the test: Chromium's own shortcut works, which is the point)
  await down(s, 'ArrowUp'); await up(s, 'ArrowUp'); await frame(s);
  await down(s, 'Space'); await up(s, 'Space'); await frame(s);
  await down(s, 'ArrowUp', 1); await up(s, 'ArrowUp', 1); await frame(s);                 // Alt + Up: a shortcut
  await down(s, 'Tab'); await up(s, 'Tab');
  await frame(s, 6);
  await focus(s);
  const ev = await s.ev('T.events.filter((e) => e.type === "keydown")');
  const byName = (code, ctrl, alt) => ev.find((e) => e.code === code && !!e.ctrl === !!ctrl && !!e.alt === !!alt);
  t.ok(byName('KeyD', true, false) && byName('KeyD', true, false).defaultPrevented === false, 'a letter with Ctrl held is left to the browser (default not prevented)');
  t.ok(byName('ArrowUp', false, false) && byName('ArrowUp', false, false).defaultPrevented === true, 'an arrow key is kept from the browser while the game has the focus');
  t.ok(byName('Space', false, false) && byName('Space', false, false).defaultPrevented === true, 'Space is kept from the browser');
  t.ok(byName('ArrowUp', false, true) && byName('ArrowUp', false, true).defaultPrevented === false, 'Alt + arrow is left to the browser');
  t.ok(byName('Tab', false, false) && byName('Tab', false, false).defaultPrevented === false, 'Tab is left to the browser');
  const seenKeys = null;
  const all = await s.ev('T.run.inputsSeen.flatMap((r) => r.keys)');
  t.ok(all.includes(7) && all.includes(82) && all.includes(44) && !all.includes(43), 'D with Ctrl held, Up, Space are in the records; Tab never is');
  void seenKeys;
  // the wheel and the context menu
  await s.ev('T.events.length = 0');
  await s.mouse('mouseWheel', 400, 225, { deltaX: 0, deltaY: -100 });
  await s.mouse('mouseWheel', 400, 225, { deltaX: 0, deltaY: -100, modifiers: 2 });
  const w = await s.ev('T.events.filter((e) => e.type === "wheel")');
  t.ok(w.length === 2 && w[0].defaultPrevented === true && w[1].defaultPrevented === false, 'the wheel is kept from the browser, but not with Ctrl (the page zoom)', JSON.stringify(w));
  await frame(s, 2);
  t.ok((await s.ev('T.run.inputsSeen.reduce((a, r) => a + r.wheel, 0)')) >= 1, 'the wheel is in the records (whole notches, up is positive)');
  const ctx = await s.ev('(() => { const e = new MouseEvent("contextmenu", { cancelable: true, bubbles: true }); T.canvas.dispatchEvent(e); return e.defaultPrevented; })()');
  t.ok(ctx === true, 'the context menu over the canvas is kept away while it has the focus');
  await s.ev('T.canvas.blur()'); await s.waitFor('document.activeElement !== T.canvas');
  const ctx2 = await s.ev('(() => { const e = new MouseEvent("contextmenu", { cancelable: true, bubbles: true }); T.canvas.dispatchEvent(e); return e.defaultPrevented; })()');
  t.ok(ctx2 === false, 'and left alone when it has not');
  await s.ev('T.events.length = 0');
  await s.mouse('mouseWheel', 400, 225, { deltaX: 0, deltaY: -100 });
  t.ok((await s.ev('T.events.filter((e) => e.type === "wheel").every((e) => !e.defaultPrevented)')), 'the wheel is left to the page while the game has no focus');

  // ---- the loop: at most 5 steps a frame, the game slows down and no step is skipped; a hidden tab; finish
  await mount(s, { view: { width: 160, height: 90, mode: 0 } });
  await focus(s);
  await s.ev('T.advance(1000/60, 2)');
  const s0 = await s.ev('T.run.steps()');
  await s.ev('T.advance(700)');
  const s1 = await s.ev('T.run.steps()');
  t.eq(s1 - s0, 5, 'a stall of 0.7 s plays 5 steps, no more');
  await s.ev('T.advance(1000/60, 10)');
  t.ok((await s.ev('T.run.steps()')) - s1 >= 9 && (await s.ev('T.run.steps()')) - s1 <= 11, 'after the stall the game goes on at its own pace (10 frames, about 10 steps)');
  await s.ev('Object.defineProperty(document, "visibilityState", { configurable: true, get: () => "hidden" }); document.dispatchEvent(new Event("visibilitychange"));');
  const h0 = await s.ev('T.run.steps()');
  await s.ev('T.advance(1000/60, 30)');
  t.ok((await s.ev('T.run.steps()')) === h0 && (await s.ev('T.hidden.slice()'))[0] === true, 'a hidden tab: no steps, onHidden(true)');
  await s.ev('Object.defineProperty(document, "visibilityState", { configurable: true, get: () => "visible" }); document.dispatchEvent(new Event("visibilitychange"));');
  await s.ev('T.advance(5000)');          // a long gap in the clock while hidden must not come back as a burst
  const h1 = (await s.ev('T.run.steps()')) - h0;
  t.ok(h1 <= 1 && (await s.ev('T.hidden.slice()')).join() === 'true,false', 'shown again: onHidden(false), and no catch-up for the hidden time (' + h1 + ' steps in the first frame)');
  await s.ev('T.advance(1000/60, 3)');
  t.ok((await s.ev('T.run.steps()')) - h0 >= 3, 'control: the steps do go on once it is shown (the silence above was the host)');
  // pause and resume
  await s.ev('T.mounted.pause()');
  const p0 = await s.ev('T.run.steps()'); await s.ev('T.advance(1000/60, 20)');
  t.ok((await s.ev('T.run.steps()')) === p0 && (await s.ev('T.mounted.paused')) === true, 'pause(): no steps');
  await s.ev('T.mounted.resume()'); await s.ev('T.advance(1000/60, 5)');
  t.ok((await s.ev('T.run.steps()')) > p0, 'resume(): steps again');
  // finish: the host stops stepping, goes on drawing, onFinish once
  await mount(s, { view: { width: 160, height: 90, mode: 0 }, finishAt: 5 });
  await s.ev('T.advance(1000/60, 20)');
  const fin = await s.ev('T.finished'), d0 = await s.ev('T.run.drawCalls');
  await s.ev('T.advance(1000/60, 10)');
  t.ok(fin && fin.steps === 5 && fin.finishReason === 1 && (await s.ev('T.run.steps()')) === 5, 'onFinish after step 5, with the results; no step after it');
  t.ok((await s.ev('T.run.drawCalls')) - d0 === 10, 'and the host goes on drawing after the finish');
  // callbacks that destroy the host and the run (what a page does when a game is over), pause, or throw
  t.eq(await s.ev('T.callbacks()'), [], 'callbacks may destroy the host and the run, pause, or throw: no step and no error after that, and the page hears its own errors');
  if (await s.ev('location.search.includes("dist")')) t.control(await s.ev('T.callbacksFault()'), 'a host that does not look whether it was destroyed');
  // a draw that traps: told once, the run goes on
  await mount(s, { view: { width: 160, height: 90, mode: 0 }, drawTraps: true });
  await s.ev('T.advance(1000/60, 30)');
  const errs = await s.ev('T.errors');
  t.ok(errs.filter((e) => e.kind === 'draw').length === 1 && (await s.ev('T.run.steps()')) >= 25, 'a trap in @on_draw is told once and the run goes on');
  // a picture the page did not give: told once, a pink square stands in
  await mount(s, { view: { width: 160, height: 90, mode: 0 }, sprites: [{ id: 5, width: 0, height: 0, pixels: null, name: 'missing.png' }], sceneSrc: '(l) => { l.clear(0x000000ff); l.sprite(5, 0, 0, 4, 4); }' });
  await s.ev('T.advance(1000/60, 5)');
  t.eq((await s.ev('T.errors')).filter((e) => e.kind === 'image').length, 1, 'a picture that was not given: onError("image") once');
  // no WebGL2: onError("webgl"), nothing steps
  const noGl = await s.ev(`(() => { const c = document.createElement('canvas'); c.getContext = () => null; document.body.appendChild(c); const errs = []; const run = T.createFakeRun({}); const h = T.host.mountHost(c, run, { sound: false, clock: T.clock, onError: (e) => errs.push(e) }); T.advance(0); T.advance(1000/60, 5); const r = { errs, steps: run.steps() }; h.destroy(); c.remove(); return r; })()`);
  t.ok(noGl.errs.length === 1 && noGl.errs[0].kind === 'webgl' && noGl.steps === 0, 'no WebGL2: onError("webgl") and nothing steps');
}

// the lost context: the picture is made again from the run's sprites; checked by reading the canvas in the same task as the frame
export async function contextTests(s, t) {
  await s.size(400, 225, 1);
  await mount(s, { view: { width: 160, height: 90, mode: 0 }, sprites: 'standin', sceneSrc: '(l) => { l.clear(0x336699ff); l.sprite(1, 0, 0, 5, 5); }' });
  const probe = `(() => { T.advance(1000/60); const c = T.canvas, k = document.createElement('canvas'); k.width = c.width; k.height = c.height; const x = k.getContext('2d'); x.drawImage(c, 0, 0); const d = x.getImageData(c.width / 2 - 20, c.height / 2 - 20, 1, 1).data; const e = x.getImageData(5, c.height / 2, 1, 1).data; return [Array.from(d), Array.from(e)]; })()`;
  const before = await s.ev(probe);
  t.ok(before[1][2] === 153 && before[0][3] === 255, 'the picture is there (clear colour in the view)', JSON.stringify(before));
  await s.ev(`window.LOSE = T.canvas.getContext('webgl2').getExtension('WEBGL_lose_context'); LOSE.loseContext();`);
  await s.waitFor('T.canvas.getContext("webgl2").isContextLost()');
  const st0 = await s.ev('T.run.steps()');
  await s.ev('T.advance(1000/60, 10)');
  t.ok((await s.ev('T.run.steps()')) - st0 >= 9 && (await s.ev('T.errors.filter((e) => e.kind === "webgl").length')) === 0, 'while the context is lost the steps go on and nothing is thrown');
  // (a lost canvas keeps showing its last picture, so there is no blank to look for; the proof is the sprite coming back from the stored definitions below)
  await s.ev('LOSE.restoreContext()');
  await s.waitFor('!T.canvas.getContext("webgl2").isContextLost()');
  await s.ev('T.advance(1000/60, 3)');
  const after = await s.ev(probe);
  t.ok(after[1][2] === 153 && after[0][0] === 255 && after[0][1] === 241, 'after the context came back the picture is made again from the run\'s sprites', JSON.stringify(after));
}
void sleep; void mouseProblems;

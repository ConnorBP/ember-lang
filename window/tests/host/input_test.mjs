// T5: a tap shorter than a step is seen; focus loss lets go of everything; keys under Ctrl are recorded and not kept from the browser; the browser's own keys
// are never taken. And: what the input state hands over is always something the core accepts.
import { InputState, keepKeyFromBrowser, keepWheelFromBrowser, wheelNotches } from '../../host/input.mjs';
import { viewBox, planFrame } from '../../host/view.mjs';
import { KEYS, BUTTON_MASK } from '../../web/ember_window_const.mjs';
import { createFakeRun } from './fake_run.mjs';

const VIEW = { width: 640, height: 360, mode: 0 };
const BOX = viewBox(VIEW, 1280, 720);
const keysOf = (rec) => { const out = []; for (let k = 0; k < 128; k++) if ((rec.keyBits[k >> 5] >>> (k & 31)) & 1) out.push(k); return out; };
const focused = (Cls = InputState) => { const i = new Cls(); i.setFocus(true); return i; };

// the control: a state without "pressed since" (a tap between two samples is lost)
class NoSince extends InputState { keyDown(code, repeat) { const k = super.keyDown(code, repeat); if (k >= 0) this.since.delete(k); return k; } pointer(x, y, b) { super.pointer(x, y, b); this.buttonsSince = 0; } }

export function tapProblems(Cls) {
  const bad = [], i = focused(Cls);
  i.keyDown('KeyW', false); i.keyUp('KeyW');
  const a = i.sample(VIEW, BOX), b = i.sample(VIEW, BOX);
  if (keysOf(a).join() !== String(KEYS.KeyW)) bad.push('a key tapped between two steps is not in the next record: ' + keysOf(a));
  if (keysOf(b).length) bad.push('the tap counts for more than one step');
  i.pointer(640, 360, 1); i.pointer(640, 360, 0);
  const c = i.sample(VIEW, BOX), d = i.sample(VIEW, BOX);
  if (c.buttons !== BUTTON_MASK.LEFT) bad.push('a click shorter than a step is lost: ' + c.buttons);
  if (d.buttons !== 0) bad.push('a click counts for more than one step');
  // held across steps: in every record
  i.keyDown('KeyD', false);
  const r = [i.sample(VIEW, BOX), i.sample(VIEW, BOX, false), i.sample(VIEW, BOX)];
  if (r.some((x) => keysOf(x).join() !== String(KEYS.KeyD))) bad.push('a held key is not in every record');
  return bad;
}

export function focusProblems(Cls) {
  const bad = [], i = focused(Cls);
  i.keyDown('KeyA', false); i.keyDown('ShiftLeft', false); i.pointer(700, 380, 3); i.wheel(2.4);
  i.setFocus(false);
  const r = i.sample(VIEW, BOX);
  if (keysOf(r).length || r.buttons || r.wheel || r.focused) bad.push('after focus loss: ' + JSON.stringify({ keys: keysOf(r), b: r.buttons, w: r.wheel, f: r.focused }));
  // a key that is still down when the focus comes back is not held until it is pressed anew (a repeat does not count)
  i.setFocus(true);
  i.keyDown('KeyA', true);
  if (keysOf(i.sample(VIEW, BOX)).length) bad.push('a repeat after the focus came back counts as a press');
  i.keyDown('KeyA', false);
  if (keysOf(i.sample(VIEW, BOX)).join() !== String(KEYS.KeyA)) bad.push('a new press after focus loss is lost');
  // Meta released: macOS sends no key up for the keys held under it
  i.keyDown('KeyC', false); i.keyUp('MetaLeft');
  if (keysOf(i.sample(VIEW, BOX, false)).length) bad.push('Meta released did not let go of the keys');
  // nothing is taken while the canvas has no focus
  const j = new Cls(); j.keyDown('KeyW', false); j.pointer(10, 10, 1);
  const q = j.sample(VIEW, BOX); if (keysOf(q).length || q.buttons || q.focused) bad.push('keys or buttons taken without focus');
  return bad;
}
// the control for focus loss: a state whose setFocus(false) forgets to let go
class NoRelease extends InputState { setFocus(on) { this.focused = !!on; } sample(v, b, w) { const r = super.sample(v, b, w); return r; } }
// NoRelease keeps the held keys; but sample() gives nothing while unfocused, so the fault shows when the focus comes back
export function focusProblemsLeak() {
  const i = new NoRelease(); i.setFocus(true); i.keyDown('KeyA', false); i.setFocus(false); i.setFocus(true);
  return keysOf(i.sample(VIEW, BOX)).length ? ['a key held before the focus was lost is held again after it came back'] : [];
}

export function browserKeyProblems(keep, keepWheel) {
  const bad = [];
  for (const code of ['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight', 'Space', 'PageUp', 'PageDown', 'Home', 'End', 'Backspace', 'Slash', 'Quote']) {
    if (!keep(code, false, false, false)) bad.push(code + ' is not kept from the browser');
    for (const mod of [[true, false, false], [false, true, false], [false, false, true]]) if (keep(code, ...mod)) bad.push(code + ' kept with a modifier: a shortcut must work');
  }
  for (const code of ['Tab', 'F1', 'F5', 'F11', 'F12', 'MetaLeft', 'MetaRight', 'KeyW', 'KeyR', 'KeyT', 'Escape', 'Enter', 'ControlLeft', 'Digit1']) if (keep(code, false, false, false)) bad.push(code + ' is kept from the browser');
  if (!keepWheel(false, false) || keepWheel(true, false) || keepWheel(false, true)) bad.push('wheel: kept unless Ctrl or Meta (the page zoom)');
  return bad;
}

export function ctrlProblems(Cls) {
  const bad = [], i = focused(Cls);
  // W while Ctrl is held: in the record, and the browser's Ctrl + W is left alone
  const k = i.keyDown('KeyW', false);
  if (k !== KEYS.KeyW) bad.push('W with Ctrl held is not recorded');
  if (keysOf(i.sample(VIEW, BOX)).join() !== String(KEYS.KeyW)) bad.push('W with Ctrl held is not in the record');
  if (keepKeyFromBrowser('KeyW', true, false, false)) bad.push('Ctrl + W was kept from the browser');
  if (i.keyDown('Tab', false) !== -1 || i.keyDown('F5', false) !== -1 || i.keyDown('MetaLeft', false) !== -1) bad.push('Tab, F5 or Meta got a key number');
  return bad;
}

// a frame loop as the host runs it: events between frames, planFrame, sample for the first step of a frame with withSince = true
export function loopProblems(sampleFirstOnly = true, hz = 144) {
  const bad = [], i = focused(), run = createFakeRun({ view: VIEW });
  let carry = 0, tapped = false, seen = 0, frames = 0;
  for (let f = 0; f < hz * 2; f++) {
    // a key goes down and up, and a wheel notch comes, in a frame that plays no step (the tap of frame 5)
    if (f === 5) { i.keyDown('Space', false); i.keyUp('Space'); i.wheel(1); tapped = true; }
    const plan = planFrame(carry, 1 / hz); carry = plan.carry;
    for (let s = 0; s < plan.steps; s++) {
      const rec = i.sample(VIEW, BOX, sampleFirstOnly ? s === 0 : true);
      if (rec.keyBits[KEYS.Space >> 5] & (1 << (KEYS.Space & 31))) seen++;
      if (rec.wheel) seen += 100;
      run.step(rec);
    }
    frames++;
    if (!sampleFirstOnly && plan.steps === 0) i.sample(VIEW, BOX, true);   // the fault: a frame without a step eats what it has collected
  }
  if (tapped && seen !== 101) bad.push('a tap and a wheel notch in a frame without a step: seen ' + seen + ' (101 wanted)');
  const n = run.steps(); if (Math.abs(n - hz * 2 / (hz / 60)) > 1.5) bad.push('steps in 2 s at ' + hz + ' Hz: ' + n);
  return bad;
}

// whatever the host hands over, the core accepts it: random events at several sizes, both modes
export function acceptedProblems(clampOff) {
  const bad = []; let seed = 99; const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed % n; };
  const codes = Object.keys(KEYS);
  for (const view of [{ width: 640, height: 360, mode: 0 }, { width: 320, height: 180, mode: 1 }, { width: 16, height: 4096, mode: 0 }]) {
    const run = createFakeRun({ view }), box = viewBox(view, 1000, 700), i = focused();
    for (let n = 0; n < 400; n++) {
      const what = rnd(6);
      if (what === 0) i.keyDown(codes[rnd(codes.length)], false);
      else if (what === 1) i.keyUp(codes[rnd(codes.length)]);
      else if (what === 2) i.pointer(rnd(4000) - 1500, rnd(3000) - 1000, rnd(32));
      else if (what === 3) i.wheel((rnd(2000) - 1000) / 7);
      else if (what === 4 && rnd(9) === 0) i.setFocus(rnd(2) === 0);
      const rec = i.sample(view, box, rnd(2) === 0);
      if (clampOff) rec.mouseX = rec.mouseX * 9;
      const st = run.step(rec);
      if (st === -2) { bad.push('BAD_INPUT for ' + JSON.stringify({ x: rec.mouseX, y: rec.mouseY, w: rec.wheel, b: rec.buttons })); break; }
    }
  }
  return bad;
}

export function inputTests(s) {
  s.eq(tapProblems(InputState), [], 'T5 a tap shorter than a step is seen, once; a held key is in every record');
  s.control(tapProblems(NoSince), 'T5 without the "pressed since" set the tap is lost');
  s.eq(focusProblems(InputState), [], 'T5 focus loss lets go of keys, buttons and wheel; a key still down counts only when pressed anew; Meta lets go');
  s.control(focusProblemsLeak(), 'T5 a state that forgets to let go on focus loss');
  s.eq(ctrlProblems(InputState), [], 'T5 W with Ctrl held is in the record and not kept from the browser; Tab, F5 and Meta are not keys');
  s.eq(browserKeyProblems(keepKeyFromBrowser, keepWheelFromBrowser), [], 'keys kept from the browser: arrows, Space, paging, Backspace, / and \'; never with Ctrl, Alt or Meta; never Tab or F-keys');
  s.control(browserKeyProblems(() => true, () => true), 'keys: everything kept (shortcuts would break)');
  s.control(browserKeyProblems(() => false, () => false), 'keys: nothing kept (the page would scroll)');
  s.eq(loopProblems(true, 144), [], 'a tap and a wheel notch in a frame with no step survive until a step (144 Hz)');
  s.eq(loopProblems(true, 30), [], 'the same at 30 Hz (2 steps a frame: the tap is in the first only)');
  s.control(loopProblems(false, 144), 'a frame without a step eats the collected input');
  s.eq(acceptedProblems(false), [], 'the record the host makes is always accepted by the core (no BAD_INPUT)');
  s.control(acceptedProblems(true), 'a mouse that is not clamped is refused by the core');
  s.eq([wheelNotches(-100, 0), wheelNotches(100, 0), wheelNotches(-3, 1), wheelNotches(-1, 2), wheelNotches(NaN, 0)], [1, -1, 1, 1, 0], 'the wheel: 100 pixels, 3 lines or 1 page are one notch; up is positive');
}

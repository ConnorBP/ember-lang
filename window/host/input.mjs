// input.mjs - what the browser host knows about keys, mouse and focus, with no DOM in it: the events of the page are handed in as plain values and
// sample() gives the record of one step (a StepInput of ember_window.d.ts). Plan section 5. Nothing here reads a clock or a window size.
import { KEYS } from '../web/ember_window_const.mjs';
import { toLogical } from './view.mjs';

const ALL_BUTTONS = 31;
const WHEEL_MOST = 127;
// the keys the page would use for itself: scrolling, quick search, going back (only while Ctrl, Alt and Meta are all up)
const KEPT_FROM_BROWSER = new Set(['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight', 'Space', 'PageUp', 'PageDown', 'Home', 'End', 'Backspace', 'Slash', 'Quote']);

/** Whether a key event must get preventDefault. Tab, F1 to F12 and Meta are the browser's and never. A shortcut (Ctrl, Alt or Meta held) is left alone. */
export function keepKeyFromBrowser(code, ctrl, alt, meta) {
  return !ctrl && !alt && !meta && KEPT_FROM_BROWSER.has(code);
}
/** The wheel is the game's unless Ctrl or Meta is held (the page's zoom). */
export function keepWheelFromBrowser(ctrl, meta) { return !ctrl && !meta; }
/** Notches of a wheel event: 100 pixels, 3 lines or 1 page are one; up (away from the player, deltaY below 0) is positive. */
export function wheelNotches(deltaY, deltaMode) {
  const per = deltaMode === 1 ? 3 : deltaMode === 2 ? 1 : 100;
  return Number.isFinite(deltaY) ? -deltaY / per : 0;
}

export class InputState {
  constructor() {
    this.held = new Set();          // key numbers held now
    this.since = new Set();         // key numbers pressed since the last sample (a tap shorter than a step)
    this.buttons = 0;               // BUTTON_MASK bits held now
    this.buttonsSince = 0;
    this.notches = 0;               // wheel, not yet given to a step
    this.focused = false;
    this.x = 0; this.y = 0;         // CSS pixels from the canvas' corner
    this.known = false;            // a pointer position has been seen
    this.over = false;              // the pointer is over the canvas (or captured)
  }
  setFocus(on) { on = !!on; if (on === this.focused) return; this.focused = on; if (!on) this.releaseAll(); }
  releaseAll() { this.held.clear(); this.since.clear(); this.buttons = 0; this.buttonsSince = 0; this.notches = 0; }
  /** A key went down. code = KeyboardEvent.code. Repeats change nothing. Returns the key number, or -1 when the key is not in the table or not counted. */
  keyDown(code, repeat) {
    const k = KEYS[code];
    if (k === undefined || repeat || !this.focused) return -1;
    this.held.add(k); this.since.add(k);
    return k;
  }
  keyUp(code) {
    if (code === 'MetaLeft' || code === 'MetaRight' || code === 'OS') { this.releaseAll(); return -1; }   // macOS sends no key up for the keys held under Meta
    const k = KEYS[code];
    if (k === undefined) return -1;
    this.held.delete(k);
    return k;
  }
  /** A pointer event: position in CSS pixels, event.buttons. */
  pointer(x, y, buttons) {
    this.x = x; this.y = y; this.known = true; this.over = true;
    const b = buttons & ALL_BUTTONS;
    if (!this.focused) { this.buttons = 0; return; }
    this.buttons = b; this.buttonsSince |= b;
  }
  pointerLeft() { this.over = false; }
  wheel(notches) { if (this.focused) this.notches += notches; }
  /**
   * The record of one step. withSince: false for the second and later steps of a frame: the taps, the buttons pressed and let go, and the wheel
   * belong to the first step only.
   */
  sample(view, box, withSince = true) {
    const bits = new Uint32Array(4);
    let buttons = 0, wheel = 0;
    if (this.focused) {
      for (const k of this.held) bits[k >> 5] |= 1 << (k & 31);
      buttons = this.buttons;
      if (withSince) {
        for (const k of this.since) bits[k >> 5] |= 1 << (k & 31);
        buttons |= this.buttonsSince;
        const whole = Math.trunc(this.notches);
        wheel = Math.max(-WHEEL_MOST, Math.min(WHEEL_MOST, whole));
        this.notches -= wheel;
      }
    }
    if (withSince) { this.since.clear(); this.buttonsSince = 0; }
    let mouseX = 0, mouseY = 0, inside = false;
    if (this.known) { const p = toLogical(view, box, this.x, this.y); mouseX = p.x; mouseY = p.y; inside = p.inside && this.over; }
    return { keyBits: bits, mouseX, mouseY, buttons: buttons & ALL_BUTTONS, wheel, mouseIn: inside, focused: this.focused };
  }
}

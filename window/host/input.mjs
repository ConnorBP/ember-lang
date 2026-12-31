// input.mjs - what the browser host knows about keys, mouse and focus, with no DOM in it: the events of the page are handed in as plain values and
// sample() gives the record of one step (a StepInput of ember_window.d.ts). Plan section 5. Nothing here reads a clock or a window size.
import { KEYS } from '../web/ember_window_const.mjs';
import { toLogical } from './view.mjs';

const ALL_BUTTONS = 31;
const WHEEL_MOST = 127;
// the keys the page would use for itself: scrolling, quick search, going back (only while Ctrl, Alt and Meta are all up)
const KEPT_FROM_BROWSER = new Set(['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight', 'Space', 'PageUp', 'PageDown', 'Home', 'End', 'Backspace', 'Slash', 'Quote']);
// The browser goes by what a key means, not by its place: the pad without NumLock scrolls (Numpad2 is ArrowDown), and quick search is wherever the layout has / and '.
// So the meaning (KeyboardEvent.key) is looked at too. What the game gets is the place alone.
const KEPT_MEANINGS = new Set(['ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight', ' ', 'PageUp', 'PageDown', 'Home', 'End', 'Backspace', '/', "'"]);
const NOTCH = 120;              // WheelEvent.wheelDelta of one notch of a mouse wheel
const MAC_TICK = 4.000244140625;             // the pixels of the smallest turn of a plain mouse wheel on a Mac, in every browser there; a faster turn gives a multiple
const LEFT_BUTTON = 0;          // MouseEvent.button
const BIT_OF_BUTTON = [1, 4, 2, 8, 16];      // MouseEvent.button (0 left, 1 middle, 2 right, 3 back, 4 forward) -> its bit in MouseEvent.buttons

/** Whether a key event must get preventDefault. Tab, F1 to F12 and Meta are the browser's and never. A shortcut (Ctrl, Alt or Meta held) is left alone. */
export function keepKeyFromBrowser(code, ctrl, alt, meta, key = '') {
  return !ctrl && !alt && !meta && (KEPT_FROM_BROWSER.has(code) || KEPT_MEANINGS.has(key));
}
/** The wheel is the game's unless Ctrl or Meta is held (the page's zoom). */
export function keepWheelFromBrowser(ctrl, meta) { return !ctrl && !meta; }
/** Every button but the left one means something to the browser: back and forward leave the page, the middle one scrolls or pastes. button = MouseEvent.button. */
export function keepButtonFromBrowser(button) { return button !== LEFT_BUTTON; }
/**
 * Notches of a wheel event; up (away from the player, deltaY below 0) is positive. A mouse wheel says so itself: wheelDelta is 120 a notch, whatever the zoom of the
 * page and the scale of the screen make of the pixels (80 at 125 %). On a Mac it does not: there an event that is a multiple of MAC_TICK is one notch. A touchpad has
 * three times the pixels as wheelDelta; its notch is 100 pixels. 3 lines or 1 page are one.
 */
export function wheelNotches(deltaY, deltaMode, wheelDelta = 0) {
  if (!Number.isFinite(deltaY)) return 0;
  if (deltaMode === 0 && deltaY !== 0 && deltaY % MAC_TICK === 0) return -Math.sign(deltaY);
  const touchpad = Math.abs(wheelDelta) === 3 * Math.abs(deltaY) && Math.abs(wheelDelta) !== NOTCH;
  if (deltaY !== 0 && Number.isFinite(wheelDelta) && wheelDelta !== 0 && wheelDelta % NOTCH === 0 && !touchpad) return wheelDelta / NOTCH;
  const per = deltaMode === 1 ? 3 : deltaMode === 2 ? 1 : 100;
  return -deltaY / per;
}
/** The same of the event itself. With Shift held browsers turn the wheel sideways: that is still the wheel. deltaMode is read first, because Firefox changes its answers to pixels for a page that does not. */
export function notchesOf(e) {
  const mode = e.deltaMode, sideways = e.shiftKey && e.deltaY === 0;
  return sideways ? wheelNotches(e.deltaX, mode, e.wheelDeltaX) : wheelNotches(e.deltaY, mode, e.wheelDeltaY);
}

export class InputState {
  constructor() {
    this.held = new Set();          // key numbers held now
    this.since = new Set();         // key numbers pressed since the last sample (a tap shorter than a step)
    this.buttons = 0;               // BUTTON_MASK bits held now
    this.buttonsSince = 0;
    this.stale = 0;                 // buttons that were let go of here (focus lost, paused) but are still down: like keys they count when they are pressed anew
    this.notches = 0;               // wheel, not yet given to a step
    this.focused = false;
    this.x = 0; this.y = 0;         // CSS pixels from the canvas' corner
    this.known = false;            // a pointer position has been seen
    this.over = false;              // the pointer is over the canvas (or captured)
  }
  setFocus(on) { on = !!on; if (on === this.focused) return; this.focused = on; if (!on) this.releaseAll(); }
  releaseAll() { this.held.clear(); this.since.clear(); this.stale |= this.buttons; this.buttons = 0; this.buttonsSince = 0; this.notches = 0; }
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
  /** A pointer event: position in CSS pixels, event.buttons, event.button (which one has changed; -1: none). */
  pointer(x, y, buttons, button = -1) {
    this.moveTo(x, y); this.over = true;
    const b = buttons & ALL_BUTTONS;
    if (!this.focused) { this.buttons = 0; this.stale = b; return; }
    this.stale &= b & ~(BIT_OF_BUTTON[button] || 0);
    this.buttons = b & ~this.stale; this.buttonsSince |= this.buttons;
  }
  pointerLeft() { this.over = false; }
  /** Where the pointer is now: also when it lies still and the canvas moves under it. */
  moveTo(x, y) { this.x = x; this.y = y; this.known = true; }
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

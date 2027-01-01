// view.mjs - the arithmetic of the browser host that needs no DOM: where the view lies in a box, window -> logical, how many steps to play.
// (plan_EMBER_WINDOW.md section 5). Everything here is pure, so Node can test it.
import { STEPS_PER_SECOND } from '../web/ember_window_const.mjs';

const MOUSE_MOST = 32767;       // the record holds an i16 and refuses -32768
const MAX_STEPS_A_FRAME = 5;
const NEAR_STEP = 0.0002;       // a frame within 0.2 ms of one step counts as one, so that 60 Hz screens do not beat
const STEP_SECONDS = 1 / STEPS_PER_SECOND;

/**
 * Fit: scale = min(W / w, H / h), the whole view is shown in the middle, the rest is border. Expand: the same scale, the view grows to the
 * whole box (at least w x h units). Sizes are CSS pixels.
 */
export function viewBox(view, cssWidth, cssHeight) {
  const w = view.width, h = view.height;
  const W = Math.max(cssWidth, 0), H = Math.max(cssHeight, 0);
  const scale = Math.min(W / w, H / h);
  if (view.mode === 1) return { scale, left: 0, top: 0, width: W, height: H, viewWidth: scale > 0 ? W / scale : w, viewHeight: scale > 0 ? H / scale : h };
  const bw = w * scale, bh = h * scale;
  return { scale, left: (W - bw) / 2, top: (H - bh) / 2, width: bw, height: bh, viewWidth: w, viewHeight: h };
}

const clamp = (v, least, most) => (v < least ? least : v > most ? most : v);

/** A point in CSS pixels from the canvas' corner -> 1/8 units from the middle of the view, rounded and clamped, and whether it is inside. */
export function toLogical(view, box, x, y) {
  const s = box.scale > 0 ? box.scale : 1;
  const lx = (x - (box.left + box.width / 2)) / s, ly = (y - (box.top + box.height / 2)) / s;
  // fit: half the view in 1/8 units (4 w, 4 h); expand: all the record holds
  const mx = view.mode === 1 ? MOUSE_MOST : Math.min(MOUSE_MOST, 4 * view.width), my = view.mode === 1 ? MOUSE_MOST : Math.min(MOUSE_MOST, 4 * view.height);
  const inside = x >= box.left && x <= box.left + box.width && y >= box.top && y <= box.top + box.height;
  return { x: clamp(Math.round(lx * 8), -mx, mx), y: clamp(Math.round(ly * 8), -my, my), inside };
}

/** How many steps to play now (at most 5), what is left over (seconds) and alpha 0..255. A game that falls behind slows down; no step is skipped. */
export function planFrame(carry, elapsed) {
  const e = elapsed > 0 && Number.isFinite(elapsed) ? elapsed : 0;
  const total = (carry > 0 && Number.isFinite(carry) ? carry : 0) + e;
  let steps = Math.floor(total / STEP_SECONDS);
  let left = total - steps * STEP_SECONDS;
  if (left > STEP_SECONDS - NEAR_STEP) { steps++; left -= STEP_SECONDS; }
  if (steps > MAX_STEPS_A_FRAME) steps = MAX_STEPS_A_FRAME;
  if (left < 0) left = 0;
  return { steps, carry: left, alpha: clamp(Math.round((left / STEP_SECONDS) * 255), 0, 255) };
}

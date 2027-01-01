// T4: the mouse at corners, middle and borders for several window sizes, both modes; and the pure parts of the host (viewBox, planFrame).
import { viewBox, toLogical, planFrame } from '../../host/view.mjs';

const SIZES = [[320, 240], [640, 360], [1280, 720], [1920, 1080], [3440, 1440], [1000, 1000], [400, 1200]];
const VIEWS = [{ width: 640, height: 360, mode: 0 }, { width: 480, height: 270, mode: 0 }, { width: 16, height: 16, mode: 0 }, { width: 4096, height: 16, mode: 0 },
  { width: 640, height: 360, mode: 1 }, { width: 480, height: 270, mode: 1 }];

// what the answer must be, worked out another way (no viewBox): the scale is the smaller of the two ratios, the middle of the view is the middle of the box
function expected(view, W, H, x, y) {
  const scale = Math.min(W / view.width, H / view.height);
  const cx = W / 2, cy = H / 2;
  let ex = Math.round(((x - cx) / scale) * 8), ey = Math.round(((y - cy) / scale) * 8);
  const mx = view.mode === 1 ? 32767 : 4 * view.width, my = view.mode === 1 ? 32767 : 4 * view.height;
  ex = Math.max(-mx, Math.min(mx, ex)); ey = Math.max(-my, Math.min(my, ey));
  let inside;
  if (view.mode === 1) inside = x >= 0 && x <= W && y >= 0 && y <= H;
  else { const bw = view.width * scale, bh = view.height * scale; inside = x >= cx - bw / 2 && x <= cx + bw / 2 && y >= cy - bh / 2 && y <= cy + bh / 2; }
  return { x: ex, y: ey, inside };
}

/** every check of T4 for one implementation of toLogical; the list of what is wrong. */
export function mouseProblems(impl) {
  const bad = [];
  for (const view of VIEWS) for (const [W, H] of SIZES) {
    const box = viewBox(view, W, H), s = box.scale;
    const pts = [[W / 2, H / 2], [box.left, box.top], [box.left + box.width, box.top + box.height], [box.left, box.top + box.height], [box.left + box.width, box.top],
      [0, 0], [W, H], [W - 1, H - 1], [box.left + box.width / 2 + 0.25, box.top + box.height / 2 - 0.75], [-30, -30], [W + 30, H / 3], [W / 3, H + 30], [box.left - 1, H / 2], [box.left + box.width + 1, H / 2]];
    for (const [x, y] of pts) {
      const got = impl(view, box, x, y), want = expected(view, W, H, x, y);
      if (got.x !== want.x || got.y !== want.y || got.inside !== want.inside) bad.push(`${view.width}x${view.height} m${view.mode} in ${W}x${H} at (${x}, ${y}): ${JSON.stringify(got)} instead of ${JSON.stringify(want)}`);
    }
    // the middle of the view is 0, 0 at every size and both modes; the corners of a fit view are +- 4 w, 4 h (1/8 units)
    const mid = impl(view, box, W / 2, H / 2);
    if (mid.x !== 0 || mid.y !== 0 || !mid.inside) bad.push(`middle of ${W}x${H}`);
    if (view.mode === 0) {
      const tl = impl(view, box, box.left, box.top), br = impl(view, box, box.left + box.width, box.top + box.height);
      if (tl.x !== -4 * view.width || tl.y !== -4 * view.height || br.x !== 4 * view.width || br.y !== 4 * view.height) bad.push(`corners of the fit view ${view.width}x${view.height} in ${W}x${H}: ${JSON.stringify([tl, br])}`);
    }
    for (const p of [[-1e9, -1e9], [1e9, 1e9]]) { const g = impl(view, box, p[0], p[1]); if (Math.abs(g.x) > 32767 || Math.abs(g.y) > 32767 || g.x === -32768 || g.y === -32768) bad.push('range at ' + p); }
  }
  return bad;
}
export const halfPixelOff = (impl) => (view, box, x, y) => impl(view, box, x + 0.5, y);

export function boxProblems() {
  const bad = [];
  for (const view of VIEWS) for (const [W, H] of SIZES) {
    const b = viewBox(view, W, H);
    if (Math.abs(b.scale - Math.min(W / view.width, H / view.height)) > 1e-9) bad.push('scale ' + view.mode + ' ' + W + 'x' + H);
    if (view.mode === 0) {
      if (b.viewWidth !== view.width || b.viewHeight !== view.height) bad.push('fit shows other than w x h');
      if (b.width > W + 1e-9 || b.height > H + 1e-9) bad.push('fit view larger than the window');
      if (Math.abs(b.left * 2 + b.width - W) > 1e-9 || Math.abs(b.top * 2 + b.height - H) > 1e-9) bad.push('fit view is not in the middle');
      if (Math.abs(b.width - W) > 1e-6 && Math.abs(b.height - H) > 1e-6) bad.push('fit view touches no side');
    } else {
      if (b.viewWidth < view.width - 1e-9 || b.viewHeight < view.height - 1e-9) bad.push('expand shows less than w x h ' + W + 'x' + H);
      if (b.left !== 0 || b.top !== 0 || b.width !== W || b.height !== H) bad.push('expand does not fill the window');
      if (Math.abs(b.viewWidth * b.scale - W) > 1e-6) bad.push('expand: view size times scale is not the window');
    }
  }
  return bad;
}

const STEP = 1 / 60;
/** frames of one length (seconds) with a little jitter; the steps and the carry as planFrame says. */
export function simulate(plan, frame, count, jitter = 0, seed = 7) {
  let carry = 0, steps = 0, r = seed; const per = [];
  for (let i = 0; i < count; i++) {
    r = (r * 1103515245 + 12345) & 0x7fffffff; const j = jitter ? ((r / 0x7fffffff) * 2 - 1) * jitter : 0;
    const p = plan(carry, frame + j); carry = p.carry; steps += p.steps; per.push(p.steps);
  }
  return { steps, per, carry };
}
export function planProblems(plan) {
  const bad = [];
  for (const [hz, name] of [[60, '60 Hz'], [144, '144 Hz'], [30, '30 Hz'], [75, '75 Hz'], [120, '120 Hz'], [240, '240 Hz']]) {
    const n = hz * 10, r = simulate(plan, 1 / hz, n, 0);
    if (Math.abs(r.steps - 600) > 1) bad.push(`${name}: ${r.steps} steps in 10 s (600 wanted)`);
  }
  // 60 Hz with jitter of 0.1 ms: one step a frame, never none and never two
  const j = simulate(plan, STEP, 600, 0.0001);
  if (j.per.some((s) => s !== 1)) bad.push('60 Hz with a little jitter beats: ' + [...new Set(j.per)].join(','));
  const hitch = plan(0, 0.5);
  if (hitch.steps !== 5) bad.push('a stall of half a second plays ' + hitch.steps + ' steps, at most 5');
  if (hitch.carry >= STEP) bad.push('after a stall the carry is a whole step or more: ' + hitch.carry);
  if (plan(0, 0.001).steps !== 0 || plan(0, -1).steps !== 0 || plan(0, NaN).steps !== 0) bad.push('no time passed but a step was played');
  const a = plan(0, STEP / 2).alpha; if (a < 120 || a > 135) bad.push('alpha of half a step is ' + a);
  for (let i = 0; i < 50; i++) { const p = plan(Math.random() * STEP, Math.random() * 0.1); if (p.alpha < 0 || p.alpha > 255 || !Number.isInteger(p.alpha) || p.steps < 0 || p.steps > 5 || p.carry < 0 || p.carry >= STEP) bad.push('range: ' + JSON.stringify(p)); }
  return bad;
}
export const noCap = (plan) => (carry, elapsed) => { const p = plan(carry, elapsed); const total = carry + (elapsed > 0 ? elapsed : 0); const steps = Math.floor(total / STEP + 0.0033); return { ...p, steps, carry: total - steps * STEP }; };
export const noTolerance = (carry, elapsed) => { const total = Math.max(carry, 0) + Math.max(elapsed > 0 ? elapsed : 0, 0); let steps = Math.floor(total / STEP), left = total - steps * STEP; if (steps > 5) steps = 5; return { steps, carry: left, alpha: Math.round(left / STEP * 255) }; };
export { viewBox, toLogical, planFrame };

// The pace of a game on screens of every rate: a server compares the length of a run with the clock (sample/check_run.mjs allows 2 % and a second), so no screen may play a game faster than that.
export function paceProblems(plan) {
  const bad = [];
  for (let hz = 20; hz <= 500; hz += 0.25) {
    let carry = 0, steps = 0; const frames = Math.round(hz * 20);
    for (let i = 0; i < frames; i++) { const p = plan(carry, 1 / hz); carry = p.carry; steps += p.steps; }
    const pace = steps / 60 / (frames / hz); if (pace > 1.013 || pace < 0.998) bad.push(`${hz} pictures a second: the game runs ${pace.toFixed(4)} times as fast as the clock`);
  }
  return bad;
}

'use strict';
// The cart's player physics, hazard motion and hitboxes, ported 1:1 from last_ember.ember (integer maths,
// truncating division like the VM). Used by the bots for lookahead; checked against the real cart every tick.
const FP = 256, GY = 120, PX = 24;
const K_NONE = 0, K_PUDDLE = 1, K_SHARD = 2, K_DROP = 3, K_FLAKE = 4, K_KINDLE = 5;
const JUMP_V = 922, FLARE_V = 742;
const A = 16, DOWN = 8;
const div = (a, b) => Math.trunc(a / b);

function flameH(heat) { return heat >= 3 ? 12 : heat === 2 ? 9 : 6; }

// one update_player step; in: {py, vy, ground, flared, prevHeld}, held, down -> mutates p
function stepPlayer(p, held, down) {
  const pressed = held && !p.prevHeld;
  if (p.ground) {
    if (pressed) { p.vy = -JUMP_V; p.ground = false; p.flared = false; }
  } else {
    if (pressed && !p.flared) { p.vy = -FLARE_V; p.flared = true; }
    let grav = 56;
    if (p.vy < 0 && held) grav = 33;
    if (p.vy < -358 && !held) p.vy = -358;
    if (down) grav = 120;
    p.vy += grav;
    p.py += p.vy;
    if (p.py >= GY * FP) { p.py = GY * FP; p.vy = 0; p.ground = true; }
  }
  p.prevHeld = held;
  if (p.inv > 0) p.inv -= 1;
}

// one hazard step (motion only), speed = this frame's g_speed; returns false when it leaves
function stepHaz(h, speed, ext) {
  h.x -= speed;
  h.t += 1;
  if (h.kind === K_DROP) {
    h.vy += 10;
    h.y += h.vy + 160;
    if (h.y >= (GY - 7) * FP) { h.kind = K_PUDDLE; h.y = GY * FP; h.w = 8; }
  } else if (h.kind === K_FLAKE) {
    h.x -= 96;
    const ph = h.t % 64;
    const bob = ph < 32 ? ph : 64 - ph;
    h.y += (bob - 16) * 3;
  } else if (h.kind === K_KINDLE) {
    h.y += (div(h.t, 8) % 2 === 0) ? 24 : -24;
  } else if (ext && ext.step) {
    ext.step(h, speed);
  }
  if (h.kind === K_NONE || h.x < -32 * FP) { h.kind = K_NONE; return false; }
  return true;
}

// hitbox of a hazard -> [x0, y0, x1, y1]
function hazBox(h, ext) {
  const x = div(h.x, FP), y = div(h.y, FP), k = h.kind;
  if (k === K_PUDDLE) return [x + 2, GY - 2, x + h.w - 2, GY + 1];
  if (k === K_SHARD) return [x + 2, y + 2, x + 7, y + 12];
  if (k === K_DROP) return [x + 1, y + 2, x + 4, y + 7];
  if (k === K_FLAKE) return [x + 1, y + 1, x + 6, y + 6];
  if (k === K_KINDLE) return [x - 2, y - 2, x + 9, y + 9];
  if (ext && ext.box) return ext.box(h, x, y);
  return [x, y, x, y];
}

function hits(b, px0, py0, px1, py1) { return px0 < b[2] && px1 > b[0] && py0 < b[3] && py1 > b[1]; }

// speed for the next frame given the dumped state (g_t is incremented before update_play)
function nextSpeed(speed, t, cap, rampEvery, ext, score) {
  if (ext && ext.nextSpeed) return ext.nextSpeed(speed, t, score);
  let s = speed;
  if ((t + 1) % rampEvery === 0 && s < cap) s += 1;
  if (s > cap) s = cap;
  return s;
}

module.exports = { FP, GY, PX, K_NONE, K_PUDDLE, K_SHARD, K_DROP, K_FLAKE, K_KINDLE, JUMP_V, FLARE_V, A, DOWN,
  div, flameH, stepPlayer, stepHaz, hazBox, hits, nextSpeed };

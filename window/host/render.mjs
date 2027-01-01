// render.mjs - the WebGL2 renderer of the browser host (plan_EMBER_WINDOW.md sections 2.8 and 5).
// A draw list (32-bit words, ember_window.hpp) becomes one instanced quad a command. Rectangles snap to whole device pixels (no seams between
// neighbours at any scale); discs, rings, lines and letters are worked out in the fragment shader; sprites and letters come from texture arrays and are
// sampled so that pixel art stays sharp at every scale. Everything is premultiplied. Draw state lives in the list; only the clip is state here.
import { DRAW, DRAW_WORDS } from '../web/ember_window_const.mjs';
import { glyphTexels, GLYPH_W, GLYPH_H } from './font.mjs';

const FLOATS = 16;           // an instance: A (4), B (4), colour (4), D (4: kind, layer, flags, spare)
const K_RECT = 0, K_FRAME = 1, K_LINE = 2, K_DISC = 3, K_RING = 4, K_SPRITE = 5, K_GLYPH = 6, K_FILL = 7;

const VERTEX = `#version 300 es
precision highp float;
layout(location=0) in vec2 corner;
layout(location=1) in vec4 aA;
layout(location=2) in vec4 aB;
layout(location=3) in vec4 aC;
layout(location=4) in vec4 aD;
uniform vec2 uCanvas;
uniform vec2 uOrigin;
uniform float uScale;
flat out vec4 vColor;
flat out vec4 vA;
flat out vec4 vB;
flat out vec2 vInfo;
out vec2 vUV;
vec2 toDev(vec2 u) { return uOrigin + u * uScale; }
void main() {
  int kind = int(aD.x + 0.5);
  vec2 dev = vec2(0.0);
  vColor = aC; vInfo = vec2(aD.x, aD.y); vA = vec4(0.0); vB = vec4(0.0); vUV = vec2(0.0);
  if (kind == ${K_RECT} || kind == ${K_FRAME}) {
    vec2 lo = floor(toDev(aA.xy) + 0.5);
    vec2 hi = max(floor(toDev(aA.xy + aA.zw) + 0.5), lo + 1.0);
    dev = mix(lo, hi, corner);
    vA = vec4(lo, hi);
    vB = vec4(max(1.0, floor(aB.x * uScale + 0.5)), 0.0, 0.0, 0.0);
  } else if (kind == ${K_LINE}) {
    vec2 p0 = toDev(aA.xy), p1 = toDev(aA.zw);
    float ht = max(aB.x * uScale * 0.5, 0.5);
    vec2 d = p1 - p0; float len = length(d);
    d = len > 0.0001 ? d / len : vec2(1.0, 0.0);
    vec2 n = vec2(-d.y, d.x);
    float e = ht + 1.0;
    dev = p0 - d * e + d * (len + 2.0 * e) * corner.x + n * e * (corner.y * 2.0 - 1.0);
    vA = vec4(p0, p1); vB = vec4(ht, 0.0, 0.0, 0.0);
  } else if (kind == ${K_DISC} || kind == ${K_RING}) {
    vec2 c = toDev(aA.xy); float r = aA.z * uScale;
    dev = c + (corner * 2.0 - 1.0) * (r + 1.0);
    vA = vec4(c, r, aA.w * uScale);
  } else if (kind == ${K_SPRITE}) {
    vec2 c = toDev(aA.xy);
    vec2 l = (corner - 0.5) * aA.zw * uScale;
    float ca = cos(aB.x), sa = sin(aB.x);
    dev = c + vec2(l.x * ca - l.y * sa, l.x * sa + l.y * ca);
    vec2 uv = corner;
    int fl = int(aD.z + 0.5);
    if ((fl & 1) != 0) uv.x = 1.0 - uv.x;
    if ((fl & 2) != 0) uv.y = 1.0 - uv.y;
    vUV = uv * aB.yz;
  } else if (kind == ${K_GLYPH}) {
    vec2 p = toDev(aA.xy); float s = aB.x * uScale;
    dev = p - vec2(s) + corner * vec2(${GLYPH_W}.0, ${GLYPH_H}.0) * s;
    vUV = corner * vec2(${GLYPH_W}.0, ${GLYPH_H}.0);
  } else {
    dev = corner * uCanvas;
  }
  gl_Position = vec4(dev.x / uCanvas.x * 2.0 - 1.0, 1.0 - dev.y / uCanvas.y * 2.0, 0.0, 1.0);
}`;

const FRAGMENT = `#version 300 es
precision highp float;
precision highp sampler2DArray;
uniform vec2 uCanvas;
uniform sampler2DArray uSprites;
uniform vec2 uSpriteSize;
uniform sampler2DArray uFont;
flat in vec4 vColor;
flat in vec4 vA;
flat in vec4 vB;
flat in vec2 vInfo;
in vec2 vUV;
out vec4 outColor;
// pixel art: the place to sample is moved to the middle of the texel, except for one screen pixel at the seam
vec4 sharp(sampler2DArray t, vec2 tex, vec2 fw, float layer, vec2 size) {
  vec2 box = clamp(fw, vec2(1e-5), vec2(1.0));
  vec2 tx = tex - 0.5 * box;
  vec2 off = smoothstep(vec2(1.0) - box, vec2(1.0), fract(tx));
  return texture(t, vec3((floor(tx) + 0.5 + off) / size, layer));
}
void main() {
  vec2 fw = fwidth(vUV);
  int kind = int(vInfo.x + 0.5);
  vec2 p = vec2(gl_FragCoord.x, uCanvas.y - gl_FragCoord.y);
  vec4 c = vColor;
  float cov = 1.0;
  if (kind == ${K_FRAME}) {
    vec2 lo = vA.xy + vB.x, hi = vA.zw - vB.x;
    if (p.x > lo.x && p.x < hi.x && p.y > lo.y && p.y < hi.y) discard;
  } else if (kind == ${K_LINE}) {
    vec2 ba = vA.zw - vA.xy;
    float h = clamp(dot(p - vA.xy, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
    cov = clamp(vB.x + 0.5 - length(p - vA.xy - ba * h), 0.0, 1.0);
  } else if (kind == ${K_DISC}) {
    cov = clamp(vA.z + 0.5 - length(p - vA.xy), 0.0, 1.0);
  } else if (kind == ${K_RING}) {
    float d = length(p - vA.xy), t = max(vA.w, 1.0);
    cov = clamp(vA.z + 0.5 - d, 0.0, 1.0) * clamp(d - (vA.z - t) + 0.5, 0.0, 1.0);
  } else if (kind == ${K_SPRITE}) {
    vec4 s = sharp(uSprites, vUV, fw, vInfo.y, uSpriteSize);
    outColor = vec4(s.rgb * c.rgb * c.a, s.a * c.a);
    return;
  } else if (kind == ${K_GLYPH}) {
    float v = sharp(uFont, vUV, fw, vInfo.y, vec2(${GLYPH_W}.0, ${GLYPH_H}.0)).r;
    outColor = vec4(c.rgb * c.a, c.a) * v;
    return;
  } else if (kind == ${K_FILL}) {
    c.a = 1.0;
  }
  outColor = vec4(c.rgb * c.a, c.a) * cov;
}`;

// A browser keeps about 16 WebGL contexts a page and then takes the oldest away, which may be the one of a game that is being played; and it notices only late that a canvas
// is gone. So a renderer that ends gives its context back, if its canvas has left the page by then. (One that is still there keeps it: the next game is often mounted on
// it at once.) A canvas that comes back later all the same gets its context again.
const owners = new WeakMap();        // canvas -> the renderer that draws on it now
const givenBack = new WeakMap();     // canvas -> the WEBGL_lose_context of the context that was given back
const LOOK_AGAIN_MS = 1000;          // for a page that takes the canvas away a little later than the host

function giveBack(canvas, gl) {
  const look = () => {
    if (canvas.isConnected !== false || owners.has(canvas) || gl.isContextLost()) return;
    const ext = gl.getExtension('WEBGL_lose_context');
    if (!ext) return;
    // without preventDefault it could never be made again; the event comes a moment after loseContext()
    canvas.addEventListener('webglcontextlost', (e) => { e.preventDefault(); if (owners.has(canvas)) setTimeout(() => ext.restoreContext(), 0); else givenBack.set(canvas, ext); }, { once: true });
    ext.loseContext();
  };
  setTimeout(look, 0); setTimeout(look, LOOK_AGAIN_MS);
}

export class Renderer {
  /** canvas: an HTMLCanvasElement or an OffscreenCanvas. Throws when WebGL2 is not there. A context that is lost just now is waited for (`lost`, contextRestored). */
  constructor(canvas, options = {}) {
    this.canvas = canvas;
    this.onError = options.onError || (() => {});
    const gl = canvas.getContext('webgl2', { alpha: false, antialias: false, depth: false, stencil: false, premultipliedAlpha: true, preserveDrawingBuffer: !!options.preserve, powerPreference: 'high-performance' });
    if (!gl) throw new Error('WebGL2 is not available');
    this.gl = gl;
    this.sprites = [];                 // what the game defined: { id, width, height, pixels | source, name }
    this.layers = new Map();           // id -> { layer, w, h }
    this.stats = { commands: 0, instances: 0, batches: 0, cut: 0 };
    this.data = new Float32Array(FLOATS * 4096);
    this.lost = gl.isContextLost();
    owners.set(canvas, this);
    if (!this.lost) { this.build(); return; }
    const ext = givenBack.get(canvas);
    if (ext) { givenBack.delete(canvas); ext.restoreContext(); }
  }

  build() {
    const gl = this.gl;
    const shader = (type, text) => { const s = gl.createShader(type); gl.shaderSource(s, text); gl.compileShader(s); if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error('shader: ' + gl.getShaderInfoLog(s)); return s; };
    const prog = this.program = gl.createProgram(), parts = [shader(gl.VERTEX_SHADER, VERTEX), shader(gl.FRAGMENT_SHADER, FRAGMENT)];
    for (const part of parts) { gl.attachShader(prog, part); gl.deleteShader(part); }      // (they go when the program goes)
    gl.linkProgram(prog);
    if (!gl.getProgramParameter(prog, gl.LINK_STATUS)) throw new Error('program: ' + gl.getProgramInfoLog(prog));
    this.u = {};
    for (const n of ['uCanvas', 'uOrigin', 'uScale', 'uSprites', 'uSpriteSize', 'uFont']) this.u[n] = gl.getUniformLocation(prog, n);
    this.vao = gl.createVertexArray();
    gl.bindVertexArray(this.vao);
    this.quad = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.quad);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STATIC_DRAW);
    gl.enableVertexAttribArray(0); gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 0, 0);
    this.instances = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.instances);
    for (let i = 1; i <= 4; i++) { gl.enableVertexAttribArray(i); gl.vertexAttribDivisor(i, 1); }
    this.capacity = 0;
    // the font: 95 letters, one layer each
    this.fontTex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D_ARRAY, this.fontTex);
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    gl.texImage3D(gl.TEXTURE_2D_ARRAY, 0, gl.R8, GLYPH_W, GLYPH_H, 95, 0, gl.RED, gl.UNSIGNED_BYTE, glyphTexels());
    this.filter(gl.TEXTURE_2D_ARRAY);
    this.spriteTex = null;
    this.uploadSprites();
    this.lost = false;
  }
  filter(target) {
    const gl = this.gl;
    gl.texParameteri(target, gl.TEXTURE_MIN_FILTER, gl.LINEAR); gl.texParameteri(target, gl.TEXTURE_MAG_FILTER, gl.LINEAR);
    gl.texParameteri(target, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE); gl.texParameteri(target, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  }

  /**
   * defs: [{ id, width, height, pixels: Uint8Array r g b a (not premultiplied) | source: TexImageSource | { width, height, data } }]. Sizes 1 to 256.
   * Kept, so that a lost context can be made again.
   */
  setSprites(defs) { this.sprites = defs.map((d) => ({ ...d })); if (!this.lost) this.uploadSprites(); }

  uploadSprites() {
    const gl = this.gl, defs = this.sprites;
    if (this.spriteTex) gl.deleteTexture(this.spriteTex);
    this.layers = new Map();
    let W = 1, H = 1;
    for (const d of defs) { W = Math.max(W, d.width); H = Math.max(H, d.height); }
    this.spriteSize = [W, H];
    const tex = this.spriteTex = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D_ARRAY, tex);
    gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
    gl.pixelStorei(gl.UNPACK_FLIP_Y_WEBGL, false);
    gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false);
    gl.texImage3D(gl.TEXTURE_2D_ARRAY, 0, gl.RGBA8, W, H, Math.max(1, defs.length), 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
    defs.forEach((d, layer) => {
      this.layers.set(d.id, { layer, w: d.width, h: d.height });
      if (d.pixels) {
        const src = d.pixels, px = new Uint8Array(d.width * d.height * 4);
        for (let i = 0; i < px.length; i += 4) { const a = src[i + 3]; px[i] = Math.round(src[i] * a / 255); px[i + 1] = Math.round(src[i + 1] * a / 255); px[i + 2] = Math.round(src[i + 2] * a / 255); px[i + 3] = a; }
        gl.texSubImage3D(gl.TEXTURE_2D_ARRAY, 0, 0, 0, layer, d.width, d.height, 1, gl.RGBA, gl.UNSIGNED_BYTE, px);
      } else if (d.source && d.source.data) {
        const src = d.source.data, px = new Uint8Array(d.width * d.height * 4);
        for (let i = 0; i < px.length; i += 4) { const a = src[i + 3]; px[i] = Math.round(src[i] * a / 255); px[i + 1] = Math.round(src[i + 1] * a / 255); px[i + 2] = Math.round(src[i + 2] * a / 255); px[i + 3] = a; }
        gl.texSubImage3D(gl.TEXTURE_2D_ARRAY, 0, 0, 0, layer, d.width, d.height, 1, gl.RGBA, gl.UNSIGNED_BYTE, px);
      } else if (d.source) {
        gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, true);
        gl.texSubImage3D(gl.TEXTURE_2D_ARRAY, 0, 0, 0, layer, d.width, d.height, 1, gl.RGBA, gl.UNSIGNED_BYTE, d.source);
        gl.pixelStorei(gl.UNPACK_PREMULTIPLY_ALPHA_WEBGL, false);
      }
    });
    this.filter(gl.TEXTURE_2D_ARRAY);
  }

  /** After 'webglcontextlost' (preventDefault was called) and before 'webglcontextrestored' no call may reach WebGL. */
  contextLost() { this.lost = true; }
  contextRestored() { this.build(); }

  grow(n) {
    if (this.data.length >= n * FLOATS) return;
    let m = this.data.length / FLOATS; while (m < n) m *= 2;
    this.data = new Float32Array(m * FLOATS);
  }

  /**
   * frame: { cssWidth, cssHeight, box (viewBox), view {width,height,mode}, border (0xRRGGBB) }. The canvas has been given its size by the caller.
   * Returns { commands, instances, batches, cut } of this frame.
   */
  render(words, frame) {
    const gl = this.gl;
    if (this.lost || gl.isContextLost()) return null;
    const bw = gl.drawingBufferWidth, bh = gl.drawingBufferHeight;
    const fx = bw / Math.max(frame.cssWidth, 1), fy = bh / Math.max(frame.cssHeight, 1);
    const box = frame.box;
    gl.viewport(0, 0, bw, bh);
    gl.disable(gl.SCISSOR_TEST);
    const b = frame.border >>> 0;
    gl.clearColor(((b >> 16) & 255) / 255, ((b >> 8) & 255) / 255, (b & 255) / 255, 1);
    gl.clear(gl.COLOR_BUFFER_BIT);
    // the view in device pixels; in fit mode nothing is drawn beside it
    const vx0 = Math.round(box.left * fx), vy0 = Math.round(box.top * fy), vx1 = Math.round((box.left + box.width) * fx), vy1 = Math.round((box.top + box.height) * fy);
    const scale = box.scale * fx, ox = (box.left + box.width / 2) * fx, oy = (box.top + box.height / 2) * fy;
    const batches = this.parse(words, scale, ox, oy, [vx0, vy0, vx1, vy1]);
    gl.useProgram(this.program);
    gl.bindVertexArray(this.vao);
    gl.uniform2f(this.u.uCanvas, bw, bh); gl.uniform2f(this.u.uOrigin, ox, oy); gl.uniform1f(this.u.uScale, scale);
    gl.uniform2f(this.u.uSpriteSize, this.spriteSize[0], this.spriteSize[1]);
    gl.activeTexture(gl.TEXTURE0); gl.bindTexture(gl.TEXTURE_2D_ARRAY, this.spriteTex); gl.uniform1i(this.u.uSprites, 0);
    gl.activeTexture(gl.TEXTURE1); gl.bindTexture(gl.TEXTURE_2D_ARRAY, this.fontTex); gl.uniform1i(this.u.uFont, 1);
    gl.enable(gl.BLEND);
    gl.blendFuncSeparate(gl.ONE, gl.ONE_MINUS_SRC_ALPHA, gl.ONE, gl.ONE_MINUS_SRC_ALPHA);
    gl.enable(gl.SCISSOR_TEST);
    const count = this.count;
    gl.bindBuffer(gl.ARRAY_BUFFER, this.instances);
    if (count > this.capacity) { this.capacity = Math.max(count, this.capacity * 2, 1024); gl.bufferData(gl.ARRAY_BUFFER, this.capacity * FLOATS * 4, gl.DYNAMIC_DRAW); }
    if (count > 0) gl.bufferSubData(gl.ARRAY_BUFFER, 0, this.data, 0, count * FLOATS);
    for (const batch of batches) {
      if (batch.count === 0) continue;
      const [x0, y0, x1, y1] = batch.rect;
      if (x1 <= x0 || y1 <= y0) continue;
      gl.scissor(x0, bh - y1, x1 - x0, y1 - y0);
      for (let i = 0; i < 4; i++) gl.vertexAttribPointer(1 + i, 4, gl.FLOAT, false, FLOATS * 4, (batch.first * FLOATS + i * 4) * 4);
      gl.drawArraysInstanced(gl.TRIANGLE_STRIP, 0, 4, batch.count);
    }
    gl.disable(gl.SCISSOR_TEST);
    this.stats = { commands: this.commands, instances: count, batches: batches.length, cut: 0 };
    return this.stats;
  }

  // draw list -> instances (this.data, this.count) and batches: runs of instances that share a scissor rectangle (device pixels, the view's and the clip's)
  parse(words, scale, ox, oy, view) {
    const f32 = new Float32Array(1), u32 = new Uint32Array(f32.buffer);
    const num = (w) => { u32[0] = w; return f32[0]; };
    let n = 0, commands = 0, rect = view;
    const batches = [];
    let cur = { first: 0, count: 0, rect };
    const open = (r) => { cur.count = n - cur.first; if (cur.count > 0) batches.push(cur); cur = { first: n, count: 0, rect: r }; rect = r; };
    const at = (kind) => {
      this.grow(n + 1);
      const o = n * FLOATS; n++;
      this.data.fill(0, o, o + FLOATS);
      this.data[o + 12] = kind;
      return o;
    };
    const colour = (o, w) => { this.data[o + 8] = (w & 255) / 255; this.data[o + 9] = ((w >>> 8) & 255) / 255; this.data[o + 10] = ((w >>> 16) & 255) / 255; this.data[o + 11] = (w >>> 24) / 255; };
    for (let i = 0; i < words.length;) {
      const op = words[i] & 255, size = words[i] >>> 8;
      if (size < 1 || i + size > words.length) break;
      commands++;
      const w = (k) => words[i + k];
      switch (op) {
        case DRAW.CLEAR: if (size >= DRAW_WORDS[op]) { const o = at(K_FILL); colour(o, w(1)); } break;
        case DRAW.RECT: if (size >= DRAW_WORDS[op]) { const o = at(K_RECT), D = this.data; D[o] = num(w(1)); D[o + 1] = num(w(2)); D[o + 2] = num(w(3)); D[o + 3] = num(w(4)); colour(o, w(5)); } break;
        case DRAW.FRAME: if (size >= DRAW_WORDS[op]) { const o = at(K_FRAME), D = this.data; D[o] = num(w(1)); D[o + 1] = num(w(2)); D[o + 2] = num(w(3)); D[o + 3] = num(w(4)); D[o + 4] = num(w(5)); colour(o, w(6)); } break;
        case DRAW.LINE: if (size >= DRAW_WORDS[op]) { const o = at(K_LINE), D = this.data; D[o] = num(w(1)); D[o + 1] = num(w(2)); D[o + 2] = num(w(3)); D[o + 3] = num(w(4)); D[o + 4] = num(w(5)); colour(o, w(6)); } break;
        case DRAW.DISC: if (size >= DRAW_WORDS[op]) { const o = at(K_DISC), D = this.data; D[o] = num(w(1)); D[o + 1] = num(w(2)); D[o + 2] = num(w(3)); colour(o, w(4)); } break;
        case DRAW.RING: if (size >= DRAW_WORDS[op]) { const o = at(K_RING), D = this.data; D[o] = num(w(1)); D[o + 1] = num(w(2)); D[o + 2] = num(w(3)); D[o + 3] = num(w(4)); colour(o, w(5)); } break;
        case DRAW.SPRITE: if (size >= DRAW_WORDS[op]) {
          const id = w(1) & 0xffff, flags = (w(1) >>> 16) & 3, L = this.layers.get(id);
          if (L) { const o = at(K_SPRITE), D = this.data, sx = num(w(4)), sy = num(w(5)); D[o] = num(w(2)); D[o + 1] = num(w(3)); D[o + 2] = sx * L.w; D[o + 3] = sy * L.h; D[o + 4] = num(w(6)); D[o + 5] = L.w; D[o + 6] = L.h; colour(o, w(7)); D[o + 13] = L.layer; D[o + 14] = flags; }
        } break;
        case DRAW.TEXT: if (size >= DRAW_WORDS[op]) {
          const x = num(w(1)), y = num(w(2)), s = num(w(3)), len = Math.min(w(5), (size - 6) * 4);
          for (let k = 0; k < len; k++) {
            let ch = (words[i + 6 + (k >> 2)] >>> ((k & 3) * 8)) & 255;
            if (ch < 32 || ch > 126) ch = 63;
            if (ch === 32) continue;
            const o = at(K_GLYPH), D = this.data; D[o] = x + k * 4 * s; D[o + 1] = y; D[o + 4] = s; colour(o, w(4)); D[o + 13] = ch - 32;
          }
        } break;
        case DRAW.CLIP: if (size >= DRAW_WORDS[op]) {
          const x0 = ox + num(w(1)) * scale, y0 = oy + num(w(2)) * scale, x1 = x0 + num(w(3)) * scale, y1 = y0 + num(w(4)) * scale;
          open([Math.max(view[0], Math.round(x0)), Math.max(view[1], Math.round(y0)), Math.min(view[2], Math.round(x1)), Math.min(view[3], Math.round(y1))]);
        } break;
        case DRAW.NOCLIP: open(view); break;
        default: break;
      }
      i += size;
    }
    cur.count = n - cur.first; if (cur.count > 0) batches.push(cur);
    this.count = n; this.commands = commands;
    return batches;
  }

  /** The drawing buffer as r g b a bytes, top row first; for tests (call in the same task as render, or make the renderer with preserve). */
  readPixels(x, y, w, h) {
    const gl = this.gl, bh = gl.drawingBufferHeight, out = new Uint8Array(w * h * 4), tmp = new Uint8Array(w * h * 4);
    gl.readPixels(x, bh - y - h, w, h, gl.RGBA, gl.UNSIGNED_BYTE, tmp);
    for (let r = 0; r < h; r++) out.set(tmp.subarray((h - 1 - r) * w * 4, (h - r) * w * 4), r * w * 4);
    return out;
  }
  destroy() {
    const gl = this.gl;
    if (!this.lost && !gl.isContextLost()) { gl.deleteProgram(this.program); gl.deleteTexture(this.spriteTex); gl.deleteTexture(this.fontTex); gl.deleteBuffer(this.quad); gl.deleteBuffer(this.instances); gl.deleteVertexArray(this.vao); }
    if (owners.get(this.canvas) === this) { owners.delete(this.canvas); giveBack(this.canvas, gl); }
  }
}

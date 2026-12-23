R"GLSL(
// The voxel world of the block spike as one fragment shader (GLSL ES 3.00), written by hand.
// Switches (a #define line in front): DIST_MAX n, SKIP 1 (jump over empty 4x4x4 bricks), ATLAS 1 (the world in a 2D texture).
precision highp float;
precision highp int;
precision highp usampler2D;
precision highp usampler3D;
#if ATLAS
uniform usampler2D u_world;      // texel (i & 4095, i >> 12) of cell i = (x * 256 + z) * 64 + y
#else
uniform usampler3D u_world;      // texel (y, z, x): a block id 1..63, or 128 | lamp << 3 | sky for air
#endif
uniform usampler3D u_brick;      // one texel per 4x4x4 cells: 0 when it is all air
uniform usampler2D u_tex;        // 16 tiles across; rows 0..7 the tile, 8..15 its half detail, 16..23 its main colour
uniform usampler2D u_blk;        // texel (id, face): tile | 128 for a glowing block
uniform usampler2D u_lut;        // texel (lamp << 3 | sky, 0): darkness
uniform vec2 u_size;             // the picture in pixels
uniform ivec3 u_dim;             // the world in cells (x, y, z)
uniform vec3 u_eye, u_f, u_r, u_u;
uniform float u_dist;
layout(location = 0) out vec2 o_px;   // palette index and brightness, both / 255

uint cell(ivec3 c) {
#if ATLAS
  int i = (c.x * 256 + c.z) * 64 + c.y;
  return texelFetch(u_world, ivec2(i & 4095, i >> 12), 0).r;
#else
  return texelFetch(u_world, c.yzx, 0).r;
#endif
}
float dark(uint v) { return float(texelFetch(u_lut, ivec2(int(v & 127u), 0), 0).r); }
float bayer(ivec2 p) {   // 0..15
  int x = p.x & 3, q = (p.x ^ p.y) & 3, y = p.y & 3;
  return float(((q & 1) << 3) | ((y & 1) << 2) | (q & 2) | (y >> 1));
}

void main() {
  vec2 px = floor(gl_FragCoord.xy);
  float u2 = (2.0 * px.x + 1.0 - u_size.x) * (160.0 / u_size.x);
  float v2 = (u_size.y - 2.0 * px.y - 1.0) * (144.0 / u_size.y);
  vec3 d = u_f + (u_r * u2 + u_u * v2) * (1.0 / 228.0);
  vec3 up = step(0.0, d);
  ivec3 is = ivec3(up) * 2 - 1;
  vec3 inv = 1.0 / max(abs(d), 1e-6);
  float len = length(d);
  ivec3 c = ivec3(floor(u_eye));
  vec3 fr = u_eye - vec3(c);
  vec3 tm = mix(fr, 1.0 - fr, up) * inv;
  vec3 lim = mix(u_eye, vec3(u_dim) - u_eye, up) * inv;
  float tend = min(min(lim.x, lim.y), min(lim.z, u_dist / len));
  float t = 0.0;
  int face = 0;
  uint m = 135u;
  for (int i = 0; i < DIST_MAX * 2; ++i) {
#if SKIP
    if (texelFetch(u_brick, (c >> 2).yzx, 0).r == 0u) {
      ivec3 b = c & ivec3(-4);
      vec3 ft = mix(u_eye - vec3(b), vec3(b + 4) - u_eye, up) * inv;
      ivec3 nc;
      if (ft.x < ft.y && ft.x < ft.z) { t = ft.x; face = 0; } else if (ft.y < ft.z) { t = ft.y; face = 1; } else { t = ft.z; face = 2; }
      if (t >= tend) break;
      nc = clamp(ivec3(floor(u_eye + d * t)), b, b + 3);
      if (face == 0) nc.x = is.x > 0 ? b.x + 4 : b.x - 1;
      else if (face == 1) nc.y = is.y > 0 ? b.y + 4 : b.y - 1;
      else nc.z = is.z > 0 ? b.z + 4 : b.z - 1;
      c = nc;
      tm = mix(u_eye - vec3(c), vec3(c + 1) - u_eye, up) * inv;
      m = cell(c);
      if (m < 128u) break;
      continue;
    }
#endif
    if (tm.x < tm.y && tm.x < tm.z) { t = tm.x; tm.x += inv.x; c.x += is.x; face = 0; }
    else if (tm.y < tm.z) { t = tm.y; tm.y += inv.y; c.y += is.y; face = 1; }
    else { t = tm.z; tm.z += inv.z; c.z += is.z; face = 2; }
    if (t >= tend) break;
    m = cell(c);
    if (m < 128u) break;
  }
  float col = 7.0, lev = 100.0;
  ivec2 ip = ivec2(px);
  if (t >= tend || m >= 128u) {                     // sky: one colour low, another high, a dithered seam; no light, no sky
    if ((m & 7u) < 4u) col = 0.0;
    else if (d.y > 0.0) {
      float h2 = dot(d.xz, d.xz), r2 = d.y * d.y;
      if (r2 * 9.0 > h2 || (r2 * 20.0 > h2 && ((ip.x + ip.y) & 1) == 1)) col = 6.0;
    }
    o_px = vec2(col, lev) / 255.0;
    return;
  }
  int kind = face == 1 ? (is.y > 0 ? 3 : 1) : face;  // 0 x side, 1 top, 2 z side, 3 underside
  uint tile = texelFetch(u_blk, ivec2(int(m), kind), 0).r;
  vec3 fp = clamp(u_eye + d * t - vec3(c), 0.0, 0.999);
  vec2 ab = face == 0 ? vec2(fp.z, 0.999 - fp.y) : (face == 1 ? fp.xz : vec2(fp.x, 0.999 - fp.y));
  float q = t * (face == 0 ? inv.x : (face == 1 ? inv.y : inv.z));   // distance over the cosine: how small a texel looks
  int detail = q < 7.93 ? 0 : (q < 15.86 ? 1 : 2);
  ivec2 tx = ivec2(ab * 8.0);
  col = float(texelFetch(u_tex, ivec2(int(tile & 127u) * 8 + tx.x, detail * 8 + tx.y), 0).r);
  bool cave = false;
  if (tile < 128u) {
    ivec3 fc = c;                                    // the air cell in front of the face carries the light
    if (face == 0) fc.x -= is.x; else if (face == 1) fc.y -= is.y; else fc.z -= is.z;
    uint f0 = cell(fc);
    float l = f0 >= 128u ? dark(f0) : 44.0;
    cave = (f0 & 7u) < 4u;
    if (detail < 2 && all(greaterThan(fc, ivec3(0))) && all(lessThan(fc, u_dim - 1))) {   // soft corners and smooth light
      ivec2 sg = ivec2(step(0.5, ab)) * 2 - 1;
      ivec3 da = face == 0 ? ivec3(0, 0, sg.x) : ivec3(sg.x, 0, 0);
      ivec3 db = face == 1 ? ivec3(0, 0, sg.y) : ivec3(0, -sg.y, 0);
      uint a = cell(fc + da), b = cell(fc + db), e = cell(fc + da + db);
      if (a != f0 || b != f0 || e != f0) {
        vec2 w = abs(ab - 0.5);
        float la = a >= 128u ? dark(a) : l + 20.0, lb = b >= 128u ? dark(b) : l + 20.0;
        float le = (a < 128u && b < 128u) ? la : (e >= 128u ? dark(e) : l + 20.0);
        l = mix(mix(l, la, w.x), mix(lb, le, w.x), w.y);
      }
    }
    l += kind == 0 ? 8.0 : (kind == 1 ? 0.0 : (kind == 2 ? 18.0 : 26.0));
    l += max(t - 0.2227 * u_dist, 0.0) * 0.9123 * float(7u - (f0 & 7u));
    lev = floor(100.0 * exp2(-0.02272 * min(l, 127.0)) + 0.5);
  }
  float fog = (t * len / u_dist - 0.75) * 64.0;      // the last quarter of the view dissolves into the sky (or into the dark)
  if (fog > 0.0 && bayer(ip) < fog) { col = cave ? 0.0 : 7.0; lev = 100.0; }
  o_px = vec2(col, lev) / 255.0;
}
)GLSL"

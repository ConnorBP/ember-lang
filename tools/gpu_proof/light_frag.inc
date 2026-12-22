R"GLSL(
// Round 2: the voxel world lit on the GPU. Every part has its own switch, so that each one's price can be measured and left out:
//   TOP     rays end above the highest block of the world           SMOOTH  soft corners and blended light at every distance
//   SUN     sunlight with real shadows: a second ray to the sun     LAMPS   the 8 nearest lamps fall off smoothly from pixel to pixel
//   LAMPRAY the nearest lamp casts shadows too (one more ray)       WATER   ripples, glints of the sun, the sky's colour at flat angles
//   MIRROR  water shows the land behind it (one more ray)           SKY     colours by the hour, sun, clouds, stars
//   SKIP    the first ray jumps over empty 4x4x4 bricks
precision highp float;
precision highp int;
precision highp usampler2D;
precision highp usampler3D;
uniform usampler3D u_world, u_brick;
uniform usampler2D u_tex, u_blk, u_lut;
uniform vec2 u_size;
uniform ivec3 u_dim;
uniform vec3 u_eye, u_f, u_r, u_u, u_sun;
uniform float u_dist, u_top, u_day, u_time;
uniform ivec4 u_sky;          // the sky's colours from the horizon up
uniform vec4 u_lamp[8];       // place and strength
layout(location = 0) out vec2 o_px;

uint cell(ivec3 c) { return texelFetch(u_world, c.yzx, 0).r; }
float dark(uint v) { return float(texelFetch(u_lut, ivec2(int(v & 127u), 0), 0).r); }
float bayer(ivec2 p) {
  int x = p.x & 3, q = (p.x ^ p.y) & 3, y = p.y & 3;
  return (float(((q & 1) << 3) | ((y & 1) << 2) | (q & 2) | (y >> 1)) + 0.5) / 16.0;
}
float hash(ivec2 p) { int h = p.x * 374761393 + p.y * 668265263; h = (h ^ (h >> 13)) * 1274126177; return float((h ^ (h >> 16)) & 65535) / 65536.0; }
float noise(vec2 p) {
  ivec2 i = ivec2(floor(p)); vec2 f = fract(p); f = f * f * (3.0 - 2.0 * f);
  return mix(mix(hash(i), hash(i + ivec2(1, 0)), f.x), mix(hash(i + ivec2(0, 1)), hash(i + ivec2(1, 1)), f.x), f.y);
}
// Where a ray that starts at `from` leaves the world, or its reach.
float ray_end(vec3 from, vec3 up, vec3 inv, float reach) {
#if TOP
  vec3 box = vec3(float(u_dim.x), u_top, float(u_dim.z));
#else
  vec3 box = vec3(u_dim);
#endif
  vec3 lim = mix(from, box - from, up) * inv;
  return min(min(lim.x, lim.y), min(lim.z, reach));
}
// A short ray from the air cell c: does a solid block stand in the way? Water, leaves and lamps let light through.
bool blocked(vec3 from, ivec3 c, vec3 d, float reach) {
  vec3 up = step(0.0, d); ivec3 is = ivec3(up) * 2 - 1; vec3 inv = 1.0 / max(abs(d), 1e-6);
  vec3 tm = mix(from - vec3(c), vec3(c + 1) - from, up) * inv;
  float tend = ray_end(from, up, inv, reach);
  for (int i = 0; i < 40; ++i) {
    float t;
    if (tm.x < tm.y && tm.x < tm.z) { t = tm.x; tm.x += inv.x; c.x += is.x; }
    else if (tm.y < tm.z) { t = tm.y; tm.y += inv.y; c.y += is.y; }
    else { t = tm.z; tm.z += inv.z; c.z += is.z; }
    if (t >= tend) return false;
    uint m = cell(c);
    if (m < 128u && m != 5u && m != 7u && m != 10u) return true;
  }
  return false;
}
vec2 sky(vec3 d, ivec2 ip) {    // colour and brightness
  float di = bayer(ip);
#if SKY
  float s = dot(d, u_sun);
  if (u_day > 0.0 && s > 0.9975) return vec2(14.0, 100.0);
  int k = int(clamp(max(d.y, 0.0) * 5.0 + di * 0.9 - (s > 0.9 && u_day > 0.0 ? (s - 0.9) * 14.0 : 0.0), 0.0, 3.0));
  if (d.y > 0.05) {
    vec2 q = d.xz / (d.y + 0.15);
    float cl = noise(q * 1.7 + vec2(u_time * 0.02, 0.0)) * 0.65 + noise(q * 4.1 + vec2(u_time * 0.03, 7.0)) * 0.35;
    if (cl > 0.62 + di * 0.08) return vec2(u_day > 0.3 ? 7.0 : (u_day > 0.0 ? 12.0 : 2.0), 60.0 + 40.0 * u_day);
    if (u_day <= 0.0 && hash(ivec2(floor(q * 24.0))) > 0.985) return vec2(7.0, 90.0);
  }
  return vec2(float(k == 0 ? u_sky.x : (k == 1 ? u_sky.y : (k == 2 ? u_sky.z : u_sky.w))), 100.0);
#else
  float h2 = dot(d.xz, d.xz), r2 = d.y * d.y;
  return vec2(d.y > 0.0 && (r2 * 9.0 > h2 || (r2 * 20.0 > h2 && ((ip.x + ip.y) & 1) == 1)) ? 6.0 : 7.0, 100.0);
#endif
}

void main() {
  vec2 px = floor(gl_FragCoord.xy);
  ivec2 ip = ivec2(px);
  float u2 = (2.0 * px.x + 1.0 - u_size.x) * (160.0 / u_size.x);
  float v2 = (u_size.y - 2.0 * px.y - 1.0) * (144.0 / u_size.y);
  vec3 d = normalize(u_f + (u_r * u2 + u_u * v2) * (1.0 / 228.0));
  vec3 up = step(0.0, d);
  ivec3 is = ivec3(up) * 2 - 1;
  vec3 inv = 1.0 / max(abs(d), 1e-6);
  ivec3 c = ivec3(floor(u_eye));
  vec3 tm = mix(u_eye - vec3(c), vec3(c + 1) - u_eye, up) * inv;
  float tend = ray_end(u_eye, up, inv, u_dist);
  float t = 0.0;
  int face = 0;
  uint m = 135u, last = 135u;
  for (int i = 0; i < 128; ++i) {
#if SKIP
    if (texelFetch(u_brick, (c >> 2).yzx, 0).r == 0u) {
      ivec3 b = c & ivec3(-4);
      vec3 ft = mix(u_eye - vec3(b), vec3(b + 4) - u_eye, up) * inv;
      if (ft.x < ft.y && ft.x < ft.z) { t = ft.x; face = 0; } else if (ft.y < ft.z) { t = ft.y; face = 1; } else { t = ft.z; face = 2; }
      if (t >= tend) break;
      ivec3 nc = clamp(ivec3(floor(u_eye + d * t)), b, b + 3);
      if (face == 0) nc.x = is.x > 0 ? b.x + 4 : b.x - 1;
      else if (face == 1) nc.y = is.y > 0 ? b.y + 4 : b.y - 1;
      else nc.z = is.z > 0 ? b.z + 4 : b.z - 1;
      c = nc;
      tm = mix(u_eye - vec3(c), vec3(c + 1) - u_eye, up) * inv;
      m = cell(c);
      if (m < 128u) break;
      last = m;
      continue;
    }
#endif
    if (tm.x < tm.y && tm.x < tm.z) { t = tm.x; tm.x += inv.x; c.x += is.x; face = 0; }
    else if (tm.y < tm.z) { t = tm.y; tm.y += inv.y; c.y += is.y; face = 1; }
    else { t = tm.z; tm.z += inv.z; c.z += is.z; face = 2; }
    if (t >= tend) break;
    m = cell(c);
    if (m < 128u) break;
    last = m;
  }
  vec2 res;
  if (t >= tend || m >= 128u) {
    res = (last & 7u) < 4u ? vec2(0.0, 100.0) : sky(d, ip);
    o_px = res / 255.0;
    return;
  }
  int kind = face == 1 ? (is.y > 0 ? 3 : 1) : face;
  uint tile = texelFetch(u_blk, ivec2(int(m), kind), 0).r;
  vec3 p = u_eye + d * t;
  vec3 fp = clamp(p - vec3(c), 0.0, 0.999);
  vec2 ab = face == 0 ? vec2(fp.z, 0.999 - fp.y) : (face == 1 ? fp.xz : vec2(fp.x, 0.999 - fp.y));
  float q = t * (face == 0 ? inv.x : (face == 1 ? inv.y : inv.z));
  int detail = q < 7.93 ? 0 : (q < 15.86 ? 1 : 2);
  ivec2 tx = ivec2(ab * 8.0);
  float col = float(texelFetch(u_tex, ivec2(int(tile & 127u) * 8 + tx.x, detail * 8 + tx.y), 0).r), lev = 100.0;
  vec3 n = vec3(0.0);
  ivec3 fc = c;
  if (face == 0) { fc.x -= is.x; n.x = -float(is.x); } else if (face == 1) { fc.y -= is.y; n.y = -float(is.y); } else { fc.z -= is.z; n.z = -float(is.z); }
  uint f0 = cell(fc);
  bool cave = (f0 & 7u) < 4u;
  float di = bayer(ip);
  if (tile < 128u) {
#if LAMPS
    #define LIGHT(v) dark((v) & 7u)
#else
    #define LIGHT(v) dark(v)
#endif
    float l = f0 >= 128u ? LIGHT(f0) : 44.0;
#if SMOOTH
    if (all(greaterThan(fc, ivec3(0))) && all(lessThan(fc, u_dim - 1))) {
#else
    if (detail < 2 && all(greaterThan(fc, ivec3(0))) && all(lessThan(fc, u_dim - 1))) {
#endif
      ivec2 sg = ivec2(step(0.5, ab)) * 2 - 1;
      ivec3 da = face == 0 ? ivec3(0, 0, sg.x) : ivec3(sg.x, 0, 0);
      ivec3 db = face == 1 ? ivec3(0, 0, sg.y) : ivec3(0, -sg.y, 0);
      uint a = cell(fc + da), b = cell(fc + db), e = cell(fc + da + db);
      if (a != f0 || b != f0 || e != f0) {
        vec2 w = abs(ab - 0.5);
        float la = a >= 128u ? LIGHT(a) : l + 20.0, lb = b >= 128u ? LIGHT(b) : l + 20.0;
        float le = (a < 128u && b < 128u) ? la : (e >= 128u ? LIGHT(e) : l + 20.0);
        l = mix(mix(l, la, w.x), mix(lb, le, w.x), w.y);
      }
    }
    l += kind == 0 ? 8.0 : (kind == 1 ? 0.0 : (kind == 2 ? 18.0 : 26.0));
    l += max(t - 0.2227 * u_dist, 0.0) * 0.9123 * float(7u - (f0 & 7u));
    float b = exp2(-0.02272 * min(l, 127.0));              // the light that comes from everywhere
#if SUN
    // Shadows follow the texels, so that their edges are pixels of the block and stay put while you walk.
    vec3 at = vec3(c) + (floor(fp * 8.0) + 0.5) / 8.0;
    if (face == 0) at.x = p.x; else if (face == 1) at.y = p.y; else at.z = p.z;
    float facing = dot(n, u_sun);
    b *= 0.25 + 0.3 * u_day;
    if (u_day > 0.0 && facing > 0.0 && (f0 & 7u) > 0u && !blocked(at + n * 0.002, fc, u_sun, 32.0)) b += (0.35 + 0.65 * facing) * 0.75 * u_day;
#endif
#if LAMPS
    if (((f0 >> 3) & 15u) > 0u) {                          // the light of the cells says whether a lamp reaches here at all
      float g = 0.0;
      for (int i = 0; i < 8; ++i) {
        vec3 v = u_lamp[i].xyz - p;
        float d2 = dot(v, v), w = max(1.0 - d2 / 100.0, 0.0);
        if (w > 0.0) {
          float f = w * w * (0.3 + 0.7 * max(dot(n, v) * inversesqrt(d2 + 0.01), 0.0)) * u_lamp[i].w;
#if LAMPRAY
          if (i == 0 && blocked(p + n * 0.002, fc, v * inversesqrt(d2), sqrt(d2) - 0.6)) f = 0.0;
#endif
          g += f;
        }
      }
      b += g;
    }
#endif
    lev = floor(100.0 * min(b, 1.0) + 0.5);
#if WATER
    if (m == 5u && kind == 1) {
      vec3 wn = normalize(vec3(sin(p.x * 2.6 + u_time * 1.3) + sin(p.z * 3.7 - u_time * 1.7 + p.x), 22.0, sin(p.z * 2.9 + u_time * 1.1) + sin(p.x * 4.1 + u_time * 1.9)));
      vec3 rd = reflect(d, wn);
      rd.y = max(rd.y, 0.02);
      float flat_ = 1.0 - max(-d.y, 0.0);
      float shine = flat_ * flat_ * flat_;
      if (u_day > 0.0 && dot(rd, u_sun) > 0.985 - di * 0.02) { col = 14.0; lev = 100.0; }
      else if (shine > di * 0.9) {
        res = sky(normalize(rd), ip + ivec2(1, 2));
#if MIRROR
        if (blocked(p + vec3(0.0, 0.002, 0.0), fc, normalize(rd), 16.0)) res = vec2(cave ? 1.0 : 4.0, 45.0 + 35.0 * u_day);
#endif
        col = res.x; lev = res.y * (0.35 + 0.65 * u_day);
      }
    }
#endif
  }
  float fog = (t / u_dist - 0.75) * 4.0;
  if (fog > di) { res = cave ? vec2(0.0, 100.0) : sky(vec3(d.x, max(d.y, 0.0), d.z), ip); col = res.x; lev = res.y; }
  o_px = vec2(col, lev) / 255.0;
}
)GLSL"

// Small shaders of the proof: a plasma, the merge of CPU drawing and shader pictures, and the cost probes.
static const char kVS3[] = "#version 300 es\nin vec2 a_pos; void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }";

static const char kPlasma[] = R"GLSL(#version 300 es
precision highp float;
uniform float u_t;
layout(location = 0) out vec2 o_px;
void main() {
  vec2 p = floor(gl_FragCoord.xy);
  float v = sin(p.x * 0.08 + u_t) + sin(p.y * 0.1 + u_t * 1.3) + sin((p.x + p.y) * 0.05 + u_t * 0.7);
  o_px = vec2(floor(8.0 + v * 2.6), 100.0) / 255.0;
}
)GLSL";

// CPU picture u_fb (0..15, or 16 for "a shader drew here") and its light plane u_lp over the shader's picture u_sh. Two
// single-byte targets, exactly the two textures the display shaders read today.
static const char kMerge[] = R"GLSL(#version 300 es
precision highp float;
uniform sampler2D u_fb, u_lp, u_sh;
uniform vec2 u_scale;
layout(location = 0) out float o_idx;
layout(location = 1) out float o_lvl;
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  float c = texelFetch(u_fb, p, 0).r;
  if (c * 255.0 > 15.5) {
    vec2 s = texelFetch(u_sh, ivec2(gl_FragCoord.xy * u_scale), 0).rg;
    o_idx = s.r; o_lvl = s.g;
  } else { o_idx = c; o_lvl = texelFetch(u_lp, p, 0).r; }
}
)GLSL";

// PROBE 0 float multiply-add, 1 sine, 2 integer hash, 3 texelFetch 3D (steps of one cell), 4 texelFetch 2D, 5 texelFetch 3D at random
static const char kProbe[] = R"GLSL(
precision highp float;
precision highp int;
precision highp usampler3D;
precision highp usampler2D;
uniform usampler3D u_world;
uniform usampler2D u_tex;
uniform float u_a, u_b;
layout(location = 0) out vec2 o_px;
void main() {
  float x = gl_FragCoord.x * 0.01;
  int h = int(gl_FragCoord.x) * 7919 + int(gl_FragCoord.y) * 104729;
  ivec3 c = ivec3(int(gl_FragCoord.x), int(gl_FragCoord.y), 0) & 63;
  for (int i = 0; i < ITER; ++i) {
#if PROBE == 0
    x = x * u_a + u_b;
#elif PROBE == 1
    x = sin(x + u_b);
#elif PROBE == 2
    h = (h ^ (h >> 13)) * 1274126177;
#elif PROBE == 3
    c.z = (c.z + 1) & 63; h += int(texelFetch(u_world, c, 0).r);
#elif PROBE == 4
    c.x = (c.x + 1) & 15; h += int(texelFetch(u_tex, c.xy & 15, 0).r);
#else
    h = h * 1664525 + 1013904223; h += int(texelFetch(u_world, ivec3(h >> 8, h >> 14, h >> 20) & 63, 0).r);
#endif
  }
  o_px = vec2(fract(x), float(h & 255) / 255.0);
}
)GLSL";

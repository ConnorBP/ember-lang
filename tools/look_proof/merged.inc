// Round 2: the look in five passes instead of eight. Things that do not read one another share a target, side by side.
//   P1 T1 240x144: the cells at 0,0 (160x144), the emission at 160,0 (80x72)       P2 T2 160x72: the emission blurred sideways at 0,0, upwards at 80,0
//   P3 T3 40x36: level 2 sideways (level 1 is finished on the way)                  P4 T4 80x72: both levels finished and added: the halo      P5 the window
#define M_LIGHT "#ifdef GL_FRAGMENT_PRECISION_HIGH\n#define PLACE highp\n#else\n#define PLACE mediump\n#endif\nprecision mediump float;\nuniform mediump sampler2D u_src;\n"
static const char kMCells[] = "void main() { vec2 cell = floor(gl_FragCoord.xy); gl_FragColor = lut(idxAt(cell), levelAt(cell)); }";
static const char kMEmit[] =
    "vec3 em(vec2 c) { vec3 e = lut(idxAt(c), 128.0 + levelAt(c)).rgb; return e * e; }\n"
    "void main() {\n"
    "  vec2 g = floor(gl_FragCoord.xy - vec2(160.0, 0.0)) * 2.0;\n"
    "  gl_FragColor = vec4(sqrt(0.25 * (em(g) + em(g + vec2(1.0, 0.0)) + em(g + vec2(0.0, 1.0)) + em(g + vec2(1.0, 1.0)))), 1.0);\n"
    "}";
static const char kMOne[] = M_LIGHT      // u_dir = 1,0 or 0,1; u_at = where in T2
    "uniform float u_w[5]; uniform PLACE vec2 u_dir, u_at;\n"
    "vec3 src(PLACE vec2 p) { vec3 t = texture2D(u_src, (clamp(p, vec2(0.0), vec2(79.0, 71.0)) + vec2(160.5, 0.5)) / vec2(240.0, 144.0)).rgb; return t * t; }\n"
    "void main() {\n"
    "  PLACE vec2 p = floor(gl_FragCoord.xy - u_at);\n"
    "  vec3 s = u_w[0] * src(p);\n"
    "  for (int k = 1; k < 5; k++) { PLACE vec2 o = u_dir * float(k); s += u_w[k] * (src(p + o) + src(p - o)); }\n"
    "  gl_FragColor = vec4(sqrt(s), 1.0);\n"
    "}";
// Nine 2 x 2 means of level 1 around x, of the texels' square roots as today; the 26 columns are read once. Past the picture's edge
// today's sampler repeats level 1's last column: L and R are those.
static const char kMWide[] = M_LIGHT
    "uniform float u_w[5], u_v[5];\n"
    "vec3 l[26];\n"
    "vec3 src(PLACE float x, PLACE float y) { vec3 t = texture2D(u_src, (vec2(clamp(x, 0.0, 79.0), y) + vec2(80.5, 0.5)) / vec2(160.0, 72.0)).rgb; return t * t; }\n"
    "void main() {\n"
    "  PLACE vec2 p = floor(gl_FragCoord.xy);\n"
    "  vec3 m[9], a[9], b[9];\n"
    "  for (int k = 0; k < 9; k++) m[k] = vec3(0.0);\n"
    "  for (int r = 0; r < 2; r++) {\n"
    "    for (int i = 0; i < 26; i++) l[i] = src(p.x * 2.0 + float(i) - 12.0, p.y * 2.0 + float(r));\n"
    "    vec3 L = vec3(0.0), R = vec3(0.0);\n"
    "    for (int k = 0; k < 9; k++) {\n"
    "      a[k] = sqrt(u_w[0] * l[2 * k + 4] + u_w[1] * (l[2 * k + 3] + l[2 * k + 5]) + u_w[2] * (l[2 * k + 2] + l[2 * k + 6]) + u_w[3] * (l[2 * k + 1] + l[2 * k + 7]) + u_w[4] * (l[2 * k] + l[2 * k + 8]));\n"
    "      b[k] = sqrt(u_w[0] * l[2 * k + 5] + u_w[1] * (l[2 * k + 4] + l[2 * k + 6]) + u_w[2] * (l[2 * k + 3] + l[2 * k + 7]) + u_w[3] * (l[2 * k + 2] + l[2 * k + 8]) + u_w[4] * (l[2 * k + 1] + l[2 * k + 9]));\n"
    "      float x = p.x + float(k) - 4.0;\n"
    "      if (abs(x) < 0.5) L = a[k];\n"
    "      if (abs(x - 39.0) < 0.5) R = b[k];\n"
    "    }\n"
    "    for (int k = 0; k < 9; k++) { float x = p.x + float(k) - 4.0; m[k] += x < -0.5 ? 2.0 * L : x > 39.5 ? 2.0 * R : a[k] + b[k]; }\n"
    "  }\n"
    "  vec3 s = u_v[0] * m[4] * m[4];\n"
    "  for (int k = 1; k < 5; k++) s += u_v[k] * (m[4 + k] * m[4 + k] + m[4 - k] * m[4 - k]);\n"
    "  gl_FragColor = vec4(0.25 * sqrt(s), 1.0);\n"
    "}";
static const char kMHalo[] = M_LIGHT     // u_src = T2, u_c = T3 (LINEAR)
    "uniform mediump sampler2D u_c; uniform float u_w[5], u_v[5]; uniform vec2 u_k;\n"
    "vec3 one(PLACE vec2 p) { vec3 t = texture2D(u_src, vec2(p.x, clamp(p.y, 0.5, 71.5)) / vec2(160.0, 72.0)).rgb; return t * t; }\n"
    "vec3 c(PLACE float x, PLACE float y) { vec3 t = texture2D(u_c, vec2(x / 80.0, (clamp(y, 0.0, 35.0) + 0.5) / 36.0)).rgb; return t * t; }\n"
    "void main() {\n"
    "  PLACE vec2 p = gl_FragCoord.xy;\n"
    "  vec3 a = u_w[0] * one(p);\n"
    "  for (int k = 1; k < 5; k++) { PLACE vec2 o = vec2(0.0, float(k)); a += u_w[k] * (one(p + o) + one(p - o)); }\n"
    "  PLACE float y = p.y * 0.5 - 0.5, r = max(floor(y), 0.0), r1 = min(floor(y) + 1.0, 35.0);\n"
    "  vec3 d0 = u_v[0] * c(p.x, r), d1 = u_v[0] * c(p.x, r1);\n"                  // level 2 on the two rows around, and between them
    "  for (int k = 1; k < 5; k++) { PLACE float o = float(k); d0 += u_v[k] * (c(p.x, r + o) + c(p.x, r - o)); d1 += u_v[k] * (c(p.x, r1 + o) + c(p.x, r1 - o)); }\n"
    "  vec3 b = mix(sqrt(d0), sqrt(d1), y - floor(y));\n"
    "  gl_FragColor = vec4(sqrt(u_k.x * a + u_k.y * b * b), 1.0);\n"
    "}";
static const char kMVs[] =
    "attribute vec2 a_pos, a_loc; uniform vec2 u_v; varying vec2 v_cell, v_uv; varying vec4 v_loc;\n"
    "void main() {\n"
    "  v_cell = a_pos / vec2(240.0, 144.0); v_uv = a_pos / vec2(160.0, 144.0);\n"
    "  vec2 d = v_uv - 0.5; float v = (1.0 - u_v.x * dot(d, d)) * u_v.y;\n"
    "  v_loc = vec4(a_loc, v, sqrt(v)); gl_Position = vec4(v_uv.x * 2.0 - 1.0, 1.0 - v_uv.y * 2.0, 0.0, 1.0);\n"
    "}";

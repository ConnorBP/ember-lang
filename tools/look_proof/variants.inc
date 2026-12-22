// Shader texts of look_proof's trials (GLSL ES 1.00). HEAD and CELL are the display's own (today_glsl.inc / display_glsl.inc).
// Common names: u_cells = the picture's colours after the look-up table, one texel a cell; u_halo = both bloom levels added up, 80x72.

// The window's vertex shader: a_pos in cells (0..160, 0..144), a_loc = the place inside its 8x8-cell tile (small numbers, so 16-bit
// floats hold it exactly enough), v_loc.z = the vignette and the Calm gain there (light the picture may reach).
static const char kVSMesh[] =
    "attribute vec2 a_pos; attribute vec2 a_loc; uniform vec4 u_look;\n"   // u_look: vignette, gain
    "varying vec2 v_uv; varying vec3 v_loc;\n"
    "void main() {\n"
    "  v_uv = a_pos / vec2(160.0, 144.0);\n"
    "  vec2 d = v_uv - 0.5;\n"
    "  v_loc = vec3(a_loc, (1.0 - u_look.x * dot(d, d)) * u_look.y);\n"
    "  gl_Position = vec4(v_uv.x * 2.0 - 1.0, 1.0 - v_uv.y * 2.0, 0.0, 1.0);\n"
    "}";
static const char kVSMeshHp[] =
    "attribute vec2 a_pos; attribute vec2 a_loc;\n"
    "varying vec2 v_uv; varying vec2 v_gp;\n"
    "void main() {\n"
    "  v_uv = a_pos / vec2(160.0, 144.0); v_gp = a_pos;\n"
    "  gl_Position = vec4(v_uv.x * 2.0 - 1.0, 1.0 - v_uv.y * 2.0, 0.0, 1.0);\n"
    "}";

// 160x144: the shown colour of each cell, dimmed by the vignette and the Calm gain; alpha = how much halo the cell accepts
static const char kFSCells[] =
    "uniform float u_vig, u_gain;\n"
    "void main() {\n"
    "  vec2 p = floor(gl_FragCoord.xy);\n"
    "  vec4 base = lut(idxAt(p), levelAt(p));\n"
    "  vec2 d = (p + 0.5) / R - 0.5;\n"
    "  gl_FragColor = vec4(base.rgb * sqrt((1.0 - u_vig * dot(d, d)) * u_gain), base.a);\n"
    "}";
// 80x72: both bloom levels added up; u_k1 and u_k2 are the look's strengths divided by their sum, so the result fits 0..1
static const char kFSHalo[] =
    "uniform sampler2D u_b1, u_b2;\n"
    "uniform float u_k1, u_k2;\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy / (R * 0.5);\n"
    "  vec3 b1 = texture2D(u_b1, uv).rgb, b2 = texture2D(u_b2, uv).rgb;\n"
    "  gl_FragColor = vec4(sqrt(u_k1 * b1 * b1 + u_k2 * b2 * b2), 1.0);\n"
    "}";
#define HP_DEF "#ifdef GL_FRAGMENT_PRECISION_HIGH\n#define HP highp\n#else\n#define HP mediump\n#endif\nprecision mediump float;\n"
#define WIN_DECL "uniform mediump sampler2D u_cells, u_halo; uniform vec4 u_gap;\nvarying HP vec2 v_uv; varying vec3 v_loc;\n"   // u_gap: 1/s, 1 - gap, sqrt(1 - gap), halo scale
// the window in 16-bit floats
static const char kFSFull[] = HP_DEF WIN_DECL
    "void main() {\n"
    "  vec4 c = texture2D(u_cells, v_uv);\n"
    "  vec3 h = texture2D(u_halo, v_uv).rgb;\n"
    "  vec2 f = fract(v_loc.xy);\n"
    "  vec3 q = c.rgb * c.rgb * ((f.x < u_gap.x ? u_gap.y : 1.0) * (f.y < u_gap.x ? u_gap.y : 1.0));\n"
    "  gl_FragColor = vec4(sqrt(q + clamp(h * h * (c.a * u_gap.w), 0.0, 1.0) * (v_loc.z - q)), 1.0);\n"
    "}";
// as kFSFull; a pixel without halo leaves early
static const char kFSEarly[] = HP_DEF WIN_DECL
    "void main() {\n"
    "  vec4 c = texture2D(u_cells, v_uv);\n"
    "  vec3 h = texture2D(u_halo, v_uv).rgb;\n"
    "  vec2 f = fract(v_loc.xy);\n"
    "  c.rgb *= (f.x < u_gap.x ? u_gap.z : 1.0) * (f.y < u_gap.x ? u_gap.z : 1.0);\n"
    "  if (h.r + h.g + h.b > 0.0) { vec3 q = c.rgb * c.rgb; c.rgb = sqrt(q + clamp(h * h * (c.a * u_gap.w), 0.0, 1.0) * (v_loc.z - q)); }\n"
    "  gl_FragColor = vec4(c.rgb, 1.0);\n"
    "}";
// the picture without halo
static const char kFSPlain[] = HP_DEF WIN_DECL
    "void main() {\n"
    "  vec2 f = fract(v_loc.xy);\n"
    "  gl_FragColor = vec4(texture2D(u_cells, v_uv).rgb * ((f.x < u_gap.x ? u_gap.z : 1.0) * (f.y < u_gap.x ? u_gap.z : 1.0)), 1.0);\n"
    "}";
// the same with 32-bit floats and the gap from the whole picture's coordinates, to see what the 16-bit floats and the tiles are worth
static const char kFSFullHp[] =
    "uniform sampler2D u_cells, u_halo; uniform vec4 u_gap; uniform vec4 u_look;\n"
    "varying vec2 v_uv; varying vec2 v_gp;\n"
    "void main() {\n"
    "  vec4 c = texture2D(u_cells, v_uv);\n"
    "  vec3 h = texture2D(u_halo, v_uv).rgb;\n"
    "  vec2 f = fract(v_gp);\n"
    "  vec3 q = c.rgb * c.rgb * ((f.x < u_gap.x ? u_gap.y : 1.0) * (f.y < u_gap.x ? u_gap.y : 1.0));\n"
    "  vec2 d = v_uv - 0.5;\n"
    "  gl_FragColor = vec4(sqrt(q + clamp(h * h * (c.a * u_gap.w), 0.0, 1.0) * ((1.0 - u_look.x * dot(d, d)) * u_look.y - q)), 1.0);\n"
    "}";
static const char kFSPlainHp[] =
    "uniform sampler2D u_cells; uniform vec4 u_gap;\n"
    "varying vec2 v_uv; varying vec2 v_gp;\n"
    "void main() {\n"
    "  vec2 f = fract(v_gp);\n"
    "  gl_FragColor = vec4(texture2D(u_cells, v_uv).rgb * ((f.x < u_gap.x ? u_gap.z : 1.0) * (f.y < u_gap.x ? u_gap.z : 1.0)), 1.0);\n"
    "}";
// one read a pixel and nothing else: the floor for any look
static const char kFSCopy[] = HP_DEF WIN_DECL "void main() { gl_FragColor = texture2D(u_cells, v_uv); }";
// 160x144: colour and halo together at the cell's middle; the window then only adds the gap, also over the halo (a visible change)
static const char kFSLit[] =
    "uniform sampler2D u_cells, u_halo; uniform vec4 u_gap; uniform vec4 u_look;\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy / R, d = uv - 0.5;\n"
    "  vec4 c = texture2D(u_cells, uv); vec3 h = texture2D(u_halo, uv).rgb, q = c.rgb * c.rgb;\n"
    "  gl_FragColor = vec4(sqrt(q + clamp(h * h * (c.a * u_gap.w), 0.0, 1.0) * ((1.0 - u_look.x * dot(d, d)) * u_look.y - q)), 1.0);\n"
    "}";
// the blur of today with 16-bit floats for the light (the coordinates stay 32-bit)
static const char kFSBlurMp[] = HP_DEF
    "uniform mediump sampler2D u_tex; uniform HP vec2 u_dst, u_off; uniform float u_w0; uniform vec4 u_w;\n"
    "vec3 tap(HP vec2 uv) { vec3 t = texture2D(u_tex, uv).rgb; return t * t; }\n"
    "void main() {\n"
    "  HP vec2 uv = gl_FragCoord.xy / u_dst;\n"
    "  vec3 s = u_w0 * tap(uv) + u_w.x * (tap(uv + u_off) + tap(uv - u_off)) + u_w.y * (tap(uv + 2.0 * u_off) + tap(uv - 2.0 * u_off))\n"
    "         + u_w.z * (tap(uv + 3.0 * u_off) + tap(uv - 3.0 * u_off)) + u_w.w * (tap(uv + 4.0 * u_off) + tap(uv - 4.0 * u_off));\n"
    "  gl_FragColor = vec4(sqrt(s), 1.0);\n"
    "}";

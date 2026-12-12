// The painted controls of the handheld as rotated rounded rectangles, and how far each lies inside the shell body's rounded outline.
// SHAPES_IN_PAGE is a function body to run in the page (this = its window); clearances() judges what it returns, in the checker's process.

export const SHAPES_IN_PAGE = `
  const d = this.document, shown = (e) => !!e && e.getClientRects().length > 0 && this.getComputedStyle(e).visibility !== 'hidden';
  const turned = (e) => {
    let m = new this.DOMMatrix();
    const chain = [];
    for (let n = e; n && n.nodeType === 1; n = n.parentElement) chain.unshift(n);
    chain.forEach((n) => { m = m.multiply(new this.DOMMatrix(this.getComputedStyle(n).transform)); });
    return Math.atan2(m.b, m.a);
  };
  const shapes = [];
  // layout size before transforms, unrounded (offsetWidth rounds to whole px); inline boxes have no used width, so they fall back
  const size = (e) => {
    const cs = this.getComputedStyle(e), w = parseFloat(cs.width), h = parseFloat(cs.height);
    if (!(w > 0 && h > 0)) return { w: e.offsetWidth, h: e.offsetHeight };
    const extra = (a, b) => cs.boxSizing === 'border-box' ? 0 : parseFloat(cs['padding' + a]) + parseFloat(cs['padding' + b]) + parseFloat(cs['border' + a + 'Width']) + parseFloat(cs['border' + b + 'Width']);
    return { w: w + extra('Left', 'Right'), h: h + extra('Top', 'Bottom') };
  };
  const add = (name, group, e, w, h, r) => {
    const b = e.getBoundingClientRect(), a = turned(e);
    shapes.push({ name: name, group: group, cx: b.left + b.width / 2, cy: b.top + b.height / 2, w: w, h: h, r: r, angle: a });
  };
  const capsule = (name, group, e) => { const z = size(e); add(name, group, e, z.w, z.h, Math.min(z.w, z.h) / 2); };
  Array.prototype.forEach.call(d.querySelectorAll('.grille i'), (e, i) => capsule('grille bar ' + (i + 1), 'grille', e));
  [['START', '#btnStart'], ['SELECT', '#btnSelect'], ['Sound', '#btnSound'], ['link', 'a.embed-open']].forEach((n) => {
    const e = d.querySelector(n[1]);
    if (shown(e) && (n[0] === 'START' || n[0] === 'SELECT' || e.closest('.controls'))) capsule(n[0], 'control', e);
  });
  [['A', '#btnA'], ['B', '#btnB']].forEach((n) => { const e = d.querySelector(n[1]), z = size(e); add(n[0], 'control', e, z.w, z.h, z.w / 2); });
  [['START label', '#btnStart span'], ['SELECT label', '#btnSelect span']].forEach((n) => { const e = d.querySelector(n[1]), z = size(e); add(n[0], 'control', e, z.w, z.h, 0); });
  const pad = d.querySelector('#dpad'), pz = size(pad), arm = parseFloat(this.getComputedStyle(pad, '::before').borderTopLeftRadius);
  add('d-pad across', 'control', pad, pz.w, pz.h / 3, arm);
  add('d-pad down', 'control', pad, pz.w / 3, pz.h, arm);
  const body = d.querySelector('.shell-body'), br = body.getBoundingClientRect(), cs = this.getComputedStyle(body);
  const radius = (side) => parseFloat(cs[side]);
  return { body: { l: br.left, t: br.top, r: br.right, b: br.bottom, tl: radius('borderTopLeftRadius'), tr: radius('borderTopRightRadius'),
    br: radius('borderBottomRightRadius'), bl: radius('borderBottomLeftRadius') }, u: parseFloat(d.getElementById('shell').getBoundingClientRect().width) / 100, shapes: shapes };`;

// the outline of a rounded rectangle turned by its angle, sampled along its corner arcs (a convex region's clearance is lowest at such points)
function outline(s, steps = 16) {
  const pts = [], hw = s.w / 2 - s.r, hh = s.h / 2 - s.r, cos = Math.cos(s.angle), sin = Math.sin(s.angle);
  [[hw, hh, 0], [-hw, hh, 0.5], [-hw, -hh, 1], [hw, -hh, 1.5]].forEach(([x, y, turn]) => {
    for (let i = 0; i <= steps; i++) {
      const t = (turn + i / (2 * steps)) * Math.PI, px = x + s.r * Math.cos(t), py = y + s.r * Math.sin(t);
      pts.push([s.cx + px * cos - py * sin, s.cy + px * sin + py * cos]);
    }
  });
  return pts;
}

// how far a point lies inside the body's outline: negative outside
function clearance(b, [x, y]) {
  const corner = (cx, cy, r, sx, sy) => ((x - cx) * sx > 0 && (y - cy) * sy > 0) ? r - Math.hypot(x - cx, y - cy) : null;
  const arc = [corner(b.l + b.tl, b.t + b.tl, b.tl, -1, -1), corner(b.r - b.tr, b.t + b.tr, b.tr, 1, -1),
    corner(b.r - b.br, b.b - b.br, b.br, 1, 1), corner(b.l + b.bl, b.b - b.bl, b.bl, -1, 1)].find((c) => c !== null);
  return arc !== undefined ? arc : Math.min(x - b.l, b.r - x, y - b.t, b.b - y);
}

// [{ name, group, clear }]: the smallest clearance of each shape's outline, in CSS px
export function clearances(snapshot) {
  return snapshot.shapes.map((s) => ({ name: s.name, group: s.group, clear: Math.min(...outline(s).map((p) => clearance(snapshot.body, p))) }));
}

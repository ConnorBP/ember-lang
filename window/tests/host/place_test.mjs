// Where the canvas lies on the page (window/host/place.mjs), with a canvas and a style made by hand: border, padding, both kinds of box-sizing, transforms, CSS zoom. The same with real pages:
// tests/browser/page_test.mjs.
import { placeOf, pointIn } from '../../host/place.mjs';

// a canvas whose content box is w x h at (left, top) of the window, with border b, padding p (all four sides), shown `scale` times as large
const made = ({ w, h, left, top, b = 0, p = 0, scale = 1, sizing = 'content-box', zoom }) => {
  const beside = 2 * (b + p), whole = sizing === 'border-box' ? beside : 0, edge = `${b}px`, pad = `${p}px`;
  return {
    canvas: { currentCSSZoom: zoom, getBoundingClientRect: () => ({ left: left - (b + p) * scale, top: top - (b + p) * scale, width: (w + beside) * scale, height: (h + beside) * scale }) },
    style: { width: `${w + whole}px`, height: `${h + whole}px`, boxSizing: sizing, borderLeftWidth: edge, borderRightWidth: edge, borderTopWidth: edge, borderBottomWidth: edge, paddingLeft: pad, paddingRight: pad, paddingTop: pad, paddingBottom: pad },
  };
};
const CASES = [{ w: 640, h: 360, left: 0, top: 0 }, { w: 640.4, h: 359.7, left: 10.25, top: 7 }, { w: 300, h: 200, left: 50, top: 60, b: 20 }, { w: 300, h: 200, left: 50, top: 60, p: 30 }, { w: 300, h: 200, left: 50, top: 60, b: 6, p: 4, sizing: 'border-box' },
  { w: 300, h: 200, left: 50, top: 60, b: 6, p: 4, scale: 0.5 }, { w: 300, h: 200, left: 50, top: 60, b: 1, p: 2, scale: 1.5, zoom: 1.5 }];

export function placeProblems(place) {
  const bad = [];
  for (const c of CASES) {
    const { canvas, style } = made(c), k = c.scale || 1, at = place(canvas, style), near = (a, b2) => Math.abs(a - b2) < 1e-6;
    if (!near(at.width, c.w) || !near(at.height, c.h)) bad.push(`${JSON.stringify(c)}: size ${at.width} x ${at.height}`);
    for (const [fx, fy] of [[0, 0], [1, 1], [0.25, 0.75]]) { const [x, y] = pointIn(at, c.left + fx * c.w * k, c.top + fy * c.h * k); if (!near(x, fx * c.w) || !near(y, fy * c.h)) bad.push(`${JSON.stringify(c)}: the point ${fx}, ${fy} of the picture is taken for ${x}, ${y}`); }
  }
  return bad;
}
// the control: the border box taken for the picture
const borderBox = (canvas, style) => { const r = canvas.getBoundingClientRect(), p = placeOf(canvas, style); return { ...p, left: r.left, top: r.top, scaleX: r.width / p.width, scaleY: r.height / p.height }; };

export function placeTests(s) {
  s.eq(placeProblems(placeOf), [], 'the canvas on the page: border, padding, box-sizing, transform and zoom move no point of the picture');
  s.control(placeProblems(borderBox), 'the border taken for a part of the picture');
  const hidden = placeOf({ getBoundingClientRect: () => ({ left: 0, top: 0, width: 0, height: 0 }) }, { width: '640px', height: '360px' });
  s.eq([hidden.width, hidden.height], [0, 0], 'a canvas that is not shown has no size, whatever its CSS says');
}

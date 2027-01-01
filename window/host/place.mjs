// place.mjs - how large the canvas is on the page, and where. The page's CSS decides that and the host only reads it: the content box, without border and padding, because
// that is where the picture is. All in CSS pixels before any transform.

const asked = new WeakMap();       // canvas -> [width, height] of its attributes before a host wrote its own numbers there

/**
 * A canvas for which CSS leaves a side open takes it from its width and height attributes, and those are the drawing buffer's: at a pixel ratio of 2 it would double with
 * every frame. So the size it has now is written down as its natural one, and the attributes no longer count. A canvas with a size in CSS does not notice.
 */
export function holdNaturalSize(canvas, win) {
  if (!asked.has(canvas)) asked.set(canvas, [canvas.width, canvas.height]);
  const [w, h] = asked.get(canvas), now = win.getComputedStyle(canvas), css = win.CSS;
  if (!css || !css.supports || !css.supports('contain-intrinsic-size', '1px 1px')) return;
  if (/^auto\b/.test(now.aspectRatio)) canvas.style.aspectRatio = `auto ${w} / ${h}`;       // (a ratio of the page's own stays)
  canvas.style.containIntrinsicSize = `${w}px ${h}px`;
  if (!/size|strict/.test(now.contain)) canvas.style.contain = now.contain === 'none' ? 'size' : now.contain === 'content' ? 'strict' : now.contain + ' size';
}

const px = (text) => parseFloat(text) || 0;

/**
 * width, height: the content box in CSS pixels (0 when it is not shown). left, top: its corner in the window; scaleX, scaleY: how much larger it is there than width and
 * height say (CSS transforms, zoom). zoom: CSS zoom alone, which counts for the device pixels too. style: getComputedStyle(canvas), which stays up to date.
 */
export function placeOf(canvas, style) {
  const r = canvas.getBoundingClientRect();
  if (!(r.width > 0 && r.height > 0)) return { width: 0, height: 0, left: 0, top: 0, scaleX: 1, scaleY: 1, zoom: 1 };
  const left = px(style.borderLeftWidth) + px(style.paddingLeft), top = px(style.borderTopWidth) + px(style.paddingTop);
  const besideX = left + px(style.paddingRight) + px(style.borderRightWidth), besideY = top + px(style.paddingBottom) + px(style.borderBottomWidth);
  const whole = style.boxSizing === 'border-box';
  const width = Math.max(0, px(style.width) - (whole ? besideX : 0)), height = Math.max(0, px(style.height) - (whole ? besideY : 0));
  const scaleX = r.width / Math.max(width + besideX, 1), scaleY = r.height / Math.max(height + besideY, 1);
  return { width, height, left: r.left + left * scaleX, top: r.top + top * scaleY, scaleX, scaleY, zoom: canvas.currentCSSZoom || 1 };
}

/** A point of the window (clientX, clientY) in CSS pixels from the content box' corner. */
export function pointIn(place, clientX, clientY) { return [(clientX - place.left) / place.scaleX, (clientY - place.top) / place.scaleY]; }

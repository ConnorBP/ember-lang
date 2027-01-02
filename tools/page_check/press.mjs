// One press of a mouse or a finger on an element of the page, for the page checks. It is given ONCE, on a thing that can be pressed:
//   before  the element is there and shown, it lies still over two pictures of the page (requestAnimationFrame, not a time: a busy machine draws two pictures
//           in a second), no transition is running on it or on a sheet it lies in, and it is what lies under its own middle;
//   after   the page got a click ON that element. A click that landed elsewhere, or none, is an error that says where the press went and where the element is now.
//           { key: true } for the handheld's own buttons: they act when the finger goes down, so down and up ON the button are what counts. A browser on a busy
//           machine takes a finger that lay there for half a second for a long one and sends no click at all; the button has done its work all the same.
// A check must not press a second time when nothing came of a press: that hides a page that loses presses (2026-12: the status line under the editor
// grew by a row four times a second and moved the panels' buttons away under the press; checks that pressed again called that luck).
//   const press = makePress(g, { touch: () => false });      g: the session of ../display/gl/cdp.mjs
//   await press("document.querySelector('#btnRun')", 'Pause');                        an expression that gives the element, and its name for the messages
//   await press(expr, 'Save', { hold: 120, ready: 20000, during: async () => {} });   hold: ms between down and up; during: what the page does meanwhile
import { sleep } from '../display/gl/cdp.mjs';

const PAGE = `(function () {
  if (window.__press) return;
  function name(e) { if (!e) return 'nothing'; if (e === document) return 'the document'; var t = (e.textContent || '').trim().replace(/\\s+/g, ' ').slice(0, 30);
    return e.tagName.toLowerCase() + (e.id ? '#' + e.id : typeof e.className === 'string' && e.className.trim() ? '.' + e.className.trim().split(/\\s+/).slice(0, 3).join('.') : '') + (t ? ' "' + t + '"' : ''); }
  function frame() { return new Promise(function (ok) { var t = setTimeout(ok, 2000); requestAnimationFrame(function () { clearTimeout(t); ok(); }); }); } // rAF with 2s fallback timeout
  function box(e) { var r = e.getBoundingClientRect(); return { l: r.left, t: r.top, w: r.width, h: r.height, x: r.left + r.width / 2, y: r.top + r.height / 2 }; }
  // the middle of the part that is on screen: a field or a panel can be longer than the window
  function middle(e) { var r = e.getBoundingClientRect(), x0 = Math.max(0, r.left), x1 = Math.min(innerWidth, r.right), y0 = Math.max(0, r.top), y1 = Math.min(innerHeight, r.bottom); return x1 - x0 >= 1 && y1 - y0 >= 1 ? { x: (x0 + x1) / 2, y: (y0 + y1) / 2 } : null; }
  function sliding(e) { return document.getAnimations().some(function (a) { return a.playState === 'running' && a.effect && a.effect.target && a.effect.target.contains(e) && a.effect.getTiming().iterations !== Infinity; }); }   // a transition, or an animation that ends (a sheet that comes up)
  function on(e, hit) { return !!hit && (e === hit || e.contains(hit) || (hit.closest && hit.closest('label') && hit.closest('label').control === e)); }
  var P = window.__press = { el: null, seen: {}, name: name };
  ['pointerdown', 'pointerup', 'click'].forEach(function (n) { window.addEventListener(n, function (ev) { if (P.el && !P.seen[n]) P.seen[n] = { on: on(P.el, ev.target), what: name(ev.target), trusted: ev.isTrusted }; }, true); });
  // the element, ready to be pressed: { x, y } or { why }
  P.ready = async function (find, ms) {
    var end = performance.now() + ms, why = 'it is not there', scrolled = false, last = null;
    P.el = null; P.seen = {};
    for (;;) {
      var e = null; try { e = find(); } catch (err) { why = 'looking for it threw: ' + err.message; }
      if (e) {
        var s = getComputedStyle(e), b = box(e);
        if (!e.isConnected || !e.getClientRects().length || s.visibility === 'hidden' || b.w < 1 || b.h < 1) { why = 'it is not shown'; last = null; }
        else if (sliding(e)) { why = 'it is still sliding'; last = null; }
        else if (e.disabled) { why = 'it is disabled'; last = null; }
        else {
          var m = middle(e), hit = m && document.elementFromPoint(m.x, m.y);
          if (last && last.e === e && last.l === b.l && last.t === b.t && last.w === b.w && last.h === b.h) {
            if (on(e, hit)) { P.el = e; return { x: m.x, y: m.y, w: b.w, h: b.h }; }
            why = (m ? name(hit) + ' lies over it' : 'it is off the screen') + ' (it is at ' + Math.round(b.l) + ',' + Math.round(b.t) + ')';
            if (!scrolled) { scrolled = true; e.scrollIntoView({ block: 'center', inline: 'nearest', behavior: 'instant' }); last = null; continue; }
          } else { why = 'it does not lie still'; }
          last = { e: e, l: b.l, t: b.t, w: b.w, h: b.h };
        }
      }
      if (performance.now() > end) return { why: why };
      await frame();
    }
  };
  P.at = function () { var e = P.el; if (!e) return 'gone'; if (!e.isConnected) return 'no longer in the page (it was drawn anew)'; if (!e.getClientRects().length) return 'no longer shown'; var b = box(e); return 'at ' + Math.round(b.l) + ',' + Math.round(b.t) + ' (' + Math.round(b.w) + ' x ' + Math.round(b.h) + ')'; };
})()`;

export function makePress(g, opts = {}) {
  let finger = 700;
  const isTouch = opts.touch || (() => g.ev("matchMedia('(pointer: coarse)').matches"));
  return async function press(expr, what, o = {}) {
    const name = what || expr;
    await g.ev(PAGE);
    const r = await g.ev(`window.__press.ready(function () { return ${expr}; }, ${o.ready || 20000})`);
    if (!r || r.why) throw new Error('cannot press ' + name + ': ' + (r ? r.why : 'no answer from the page') + ' (after ' + (o.ready || 20000) / 1000 + ' s)');
    // the events are sent one after the other without waiting for the page's answer between them: a finger does not stay down because the page is busy
    const sent = [];
    if (await isTouch()) {
      sent.push(g.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x: r.x, y: r.y, id: ++finger }] }));
      if (o.during) { await sent[0]; await o.during(); }
      if (o.hold) await sleep(o.hold);
      sent.push(g.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] }));
    } else {
      const m = (type) => g.send('Input.dispatchMouseEvent', { type, x: r.x, y: r.y, button: type === 'mouseMoved' ? 'none' : 'left', buttons: type === 'mousePressed' ? 1 : 0, clickCount: 1, pointerType: 'mouse' });
      sent.push(m('mouseMoved'), m('mousePressed'));
      if (o.during) { await sent[1]; await o.during(); }
      if (o.hold) await sleep(o.hold);
      sent.push(m('mouseReleased'));
    }
    await Promise.all(sent);
    // (no __press: the press opened another page)
    let seen = null;
    for (let t = 0; t < (o.answer || 10000); t += 50) { seen = await g.ev('window.__press && window.__press.el ? window.__press.seen : { click: { on: true } }'); if (seen && (seen.click || (o.key && seen.pointerup))) break; await sleep(50); }
    const got = seen && (o.key ? seen.pointerdown && seen.pointerdown.on && seen.pointerup : seen.click);
    if (!got || !got.on) {
      const w = (k) => (seen && seen[k] ? seen[k].what : 'none');
      throw new Error('the press on ' + name + ' at ' + Math.round(r.x) + ',' + Math.round(r.y) + ' was lost: down on ' + w('pointerdown') + ', up on ' + w('pointerup') + ', click on ' + w('click') + '; the element is now ' + (await g.ev('window.__press ? window.__press.at() : "in another page"')));
    }
    return r;
  };
}

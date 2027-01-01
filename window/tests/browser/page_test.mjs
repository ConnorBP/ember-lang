// What pages do to a host that the plan did not think of: a canvas without a size in CSS, with a border, in the middle of a page; mouse buttons and keys that mean something to the
// browser; sound before the page was used; many games one after another; a run that is over, or gone. Real events, the test's clock. Every guard is taken out of the built host once.

// runs in the page. Mounts a host on a canvas of its own; `o`: css, attrs, run (options of the stand-in), host (options). Everything is in window.P.
const HELPERS = `(() => {
  const P = window.P = {};
  P.scene = (l) => { l.clear(0x336699ff); };
  P.make = (mountHost, o = {}) => {
    const c = o.canvas || document.createElement('canvas'); if (o.css !== undefined) c.style.cssText = o.css; for (const k in o.attrs || {}) c.setAttribute(k, o.attrs[k]);
    if (!o.canvas) document.body.appendChild(c);
    const run = o.theRun || T.createFakeRun({ view: { width: 160, height: 90, mode: 0 }, scene: P.scene, ...(o.run || {}) }), g = { canvas: c, run, errors: [], ends: [], focus: [], stepsAsked: 0 };
    g.host = mountHost(c, run, { sound: false, ...(o.real ? {} : { clock: T.clock }), onError: (e) => g.errors.push(e), onFinish: (e) => g.ends.push(e), onFocus: (f) => g.focus.push(f), ...(o.host || {}) });
    return P.now = g;
  };
  P.end = (g = P.now) => { g.host.destroy(); g.canvas.remove(); };
  P.frames = (n) => new Promise((r) => { const f = () => (n-- > 0 ? requestAnimationFrame(f) : r(1)); f(); });
  P.pixel = (c) => { const k = document.createElement('canvas'); k.width = c.width; k.height = c.height; const x = k.getContext('2d'); x.drawImage(c, 0, 0); return Array.from(x.getImageData(c.width >> 1, c.height >> 1, 1, 1).data); };

  // canvases whose size CSS does not say, or not both sides: each beside a twin that no host touches (auto: the page's own style sheet gives every canvas a size)
  P.sizes = async (mountHost) => {
    const bad = [];
    for (const [given, attrs] of [['', {}], ['', { width: 64, height: 36 }], ['width:50%', {}], ['width:30%;height:auto', { width: 64, height: 36 }], ['max-width:100%', { width: 200, height: 90 }], ['width:200px;aspect-ratio:4/3', {}], ['width:200px;height:100px', { width: 7, height: 9 }]]) {
      const css = 'position:static;width:auto;height:auto;' + given, twin = document.createElement('canvas'); twin.style.cssText = css; for (const k in attrs) twin.setAttribute(k, attrs[k]);
      document.body.appendChild(twin); const want = twin.getBoundingClientRect(), w = want.width, h = want.height; twin.remove();
      const g = P.make(mountHost, { css, attrs, host: { pixelRatio: () => 2 } }); T.advance(0);
      for (let i = 0; i < 6; i++) T.advance(1000 / 60);
      const r = g.canvas.getBoundingClientRect(), what = 'canvas ' + JSON.stringify(attrs) + ' "' + given + '"';
      if (Math.abs(r.width - w) > 1 || Math.abs(r.height - h) > 1) bad.push(what + ': ' + r.width + ' x ' + r.height + ' on the page instead of ' + w + ' x ' + h);
      else if (Math.abs(g.canvas.width - 2 * w) > 1 || Math.abs(g.canvas.height - 2 * h) > 1) bad.push(what + ': ' + g.canvas.width + ' x ' + g.canvas.height + ' pixels');
      P.end(g);
    }
    return bad;
  };
  // the canvas in a scrolled page; every point is asked for as a real event would come (clientX, clientY)
  P.mouse = (mountHost) => {
    const bad = [];
    for (const [css, left, top, k] of [['width:320px;height:180px', 0, 0, 1], ['width:320px;height:180px;border:20px solid red', 20, 20, 1], ['width:320px;height:180px;padding:9px 5px 3px 30px', 30, 9, 1],
      ['width:360px;height:220px;box-sizing:border-box;border:15px solid red;padding:5px', 20, 20, 1], ['width:320px;height:180px;border:20px solid red;transform:scale(0.5);transform-origin:0 0', 10, 10, 0.5]]) {
      const g = P.make(mountHost, { css: 'position:absolute;left:33px;top:21px;' + css }); T.advance(0);
      for (const [x, y] of [[0, 0], [160, 90], [319, 5], [320, 180]]) {
        g.canvas.dispatchEvent(new PointerEvent('pointermove', { bubbles: true, clientX: 33 + left + x * k, clientY: 21 + top + y * k }));
        T.advance(1000 / 60); const r = g.run.inputsSeen[g.run.inputsSeen.length - 1], wx = (x - 160) * 4, wy = (y - 90) * 4;
        if (Math.abs(r.x - wx) > 1 || Math.abs(r.y - wy) > 1) bad.push(css + ': the point ' + x + ', ' + y + ' of the picture gives ' + r.x + ', ' + r.y + ' instead of ' + wx + ', ' + wy);
      }
      P.end(g);
    }
    // the canvas moves under a pointer that lies still
    const g = P.make(mountHost, { css: 'position:absolute;left:0;top:0;width:320px;height:180px' }); T.advance(0);
    g.canvas.dispatchEvent(new PointerEvent('pointermove', { bubbles: true, clientX: 160, clientY: 90 })); T.advance(1000 / 60); g.canvas.style.left = '-40px'; T.advance(1000 / 60);
    const r = g.run.inputsSeen[g.run.inputsSeen.length - 1]; if (r.x !== 160 || r.y !== 0) bad.push('the canvas moved 40 pixels under a still pointer: ' + r.x + ', ' + r.y + ' instead of 160, 0');
    P.end(g); return bad;
  };
  // one game stays while thirty others come and go
  P.many = async (mountHost) => {
    const bad = [], css = 'position:absolute;left:0;top:0;width:160px;height:90px', stays = P.make(mountHost, { css, real: true }); await P.frames(3);
    const kept = [];   // (the page holds on to its canvases, as a page may: else the browser can clear them away by itself, and with them what a host forgot)
    for (let i = 0; i < 30; i++) { const g = P.make(mountHost, { css, real: true }); await P.frames(2); P.end(g); kept.push(g.canvas); }
    await P.frames(10);
    if (stays.canvas.getContext('webgl2').isContextLost()) bad.push('the game that stayed has lost its WebGL context to the ones that are gone');
    P.end(stays); kept.length = 0; return bad;
  };
  P.over = (mountHost) => {
    const bad = [], css = 'width:160px;height:90px';
    const a = P.make(mountHost, { css, run: { finishAt: 3 } }); T.advance(0); T.advance(1000 / 60, 6); if (a.ends.length !== 1) bad.push('the stand-in did not finish');
    a.host.destroy(); const b = P.make(mountHost, { canvas: a.canvas, theRun: a.run }); T.advance(0); T.advance(1000 / 60, 6);
    if (b.ends.length !== 1 || b.ends[0].steps !== 3 || b.errors.length) bad.push('a finished run mounted again: ' + b.ends.length + ' ends, errors ' + JSON.stringify(b.errors)); P.end(b);
    const c = P.make(mountHost, { css }); T.advance(0); T.advance(1000 / 60, 2); c.run.draw = c.run.step = () => { throw new Error('this run was destroyed'); }; T.advance(1000 / 60, 9);
    if (c.errors.length !== 1 || c.errors[0].kind !== 'engine') bad.push('a run that is gone is told ' + c.errors.length + ' times'); P.end(c); return bad;
  };
  // the contexts of sound a page's games leave behind
  const Real = window.AudioContext; P.contexts = [];
  window.AudioContext = function (...a) { const c = new Real(...a); P.contexts.push(c); return c; };
  return 1;
})()`;

const press = async (s, code, key, vk) => { await s.key('rawKeyDown', code, key, vk); await s.key('keyUp', code, key, vk); };

export async function pageTests(s, t, built) {
  await s.size(800, 600, 1);
  await s.ev(HELPERS);
  await s.ev('T.canvas.style.display = "none"; 1');
  const both = async (name, what, control, ...pairs) => {
    t.eq(await s.ev(`P.${name}(T.host.mountHost)`), [], what);
    if (built) t.control(await s.ev(`T.faulty(...${JSON.stringify(pairs)}).then((m) => P.${name}(m.mountHost))`), control);
  };
  await both('sizes', 'a canvas without a size in CSS, or with one side open, keeps the size it has on the page, sharp at a pixel ratio of 2', 'a host that lets the drawing buffer decide the size (it doubles with every frame)', ['holdNaturalSize(canvas, win);', '']);
  await both('mouse', 'the mouse is right in a canvas with border, padding and transform, and when the canvas moves under it', 'a host that takes the border for a part of the picture', ['left: r.left + left * scaleX', 'left: r.left']);
  await both('over', 'a finished run mounted again tells onFinish; a run that is gone is told once', 'a host that does not look at the run it is given', ['run.status() !== STATUS.RUNNING) { stop', 'false) { stop']);
  await both('many', 'a game that stays keeps its picture while 30 others come and go', 'renderers that keep their WebGL context', ['giveBack(this.canvas, gl);', '']);

  // a canvas that comes back after its context was given back
  await s.ev(`(() => { const g = P.make(T.host.mountHost, { css: 'width:160px;height:90px', real: true }); return 1; })()`);
  await s.ev('P.frames(3)'); await s.ev('P.back = P.now.canvas; P.end(); 1');
  await s.waitFor('P.back.getContext("webgl2").isContextLost()');
  await s.ev('document.body.appendChild(P.back); P.make(T.host.mountHost, { canvas: P.back, real: true }); 1');
  await s.waitFor('!P.back.getContext("webgl2").isContextLost()');
  const colour = await s.ev('(async () => { await P.frames(5); return new Promise((r) => requestAnimationFrame(() => { P.probe = null; const c = P.back; setTimeout(() => r(1), 0); })); })()'); void colour;
  t.ok(await s.ev('P.now.errors.length === 0 && P.now.run.drawCalls > 3 && P.back.getContext("webgl2").getError() === 0'), 'a canvas that comes back after its host was gone gets a picture again', JSON.stringify(await s.ev('[P.now.errors, P.now.run.drawCalls]')));
  await s.ev('P.end(); 1');

  // the mouse buttons that would leave the page
  await s.ev('P.pops = 0; history.pushState({}, "", "#one"); history.pushState({}, "", "#two"); window.addEventListener("popstate", () => { P.pops++; }); 1');
  const sideButtons = async (mount) => {
    await s.ev(`Promise.resolve(${mount}).then((m) => { P.make(m, { css: 'position:absolute;left:0;top:0;width:320px;height:180px' }); T.advance(0); return 1; })`);
    await s.ev('P.pops = 0; 1');
    for (const [button, bit] of [['left', 1], ['middle', 4], ['back', 8], ['forward', 16], ['back', 8]]) { await s.mouse('mousePressed', 100, 100, { button, buttons: bit, clickCount: 1 }); await s.ev('T.advance(1000 / 60)'); await s.mouse('mouseReleased', 100, 100, { button, buttons: 0, clickCount: 1 }); await s.ev('T.advance(1000 / 60)'); }
    await s.ev('new Promise((r) => { history.pushState({}, "", "#three"); setTimeout(r, 50); })');
    const got = await s.ev('({ pops: P.pops, seen: [...new Set(P.now.run.inputsSeen.map((r) => r.buttons))].sort((a, b) => a - b) })'); await s.ev('P.end(); 1'); return got;
  };
  t.eq(await sideButtons('T.host.mountHost'), { pops: 0, seen: [0, 1, 4, 8, 16] }, 'back and forward on the mouse are buttons of the game and do not leave the page');
  if (built) t.control((await sideButtons(`T.faulty(['input.focused && keepButtonFromBrowser', 'false && keepButtonFromBrowser']).then((m) => m.mountHost)`)).pops > 0 ? ['left'] : [], 'a host that leaves the buttons to the browser');

  // keys by their meaning, the wheel by its notches
  await s.ev(`P.make(T.host.mountHost, { css: 'position:absolute;left:0;top:0;width:320px;height:180px' }); T.advance(0); P.now.host.focus(); T.events.length = 0; 1`);
  await press(s, 'Numpad2', 'ArrowDown', 40); await press(s, 'Digit7', '/', 55); await press(s, 'KeyW', 'z', 90);
  await s.ev('T.advance(1000 / 60)');
  t.eq(await s.ev('T.events.filter((e) => e.type === "keydown").map((e) => [e.code, e.defaultPrevented])'), [['Numpad2', true], ['Digit7', true], ['KeyW', false]], 'the pad without NumLock does not scroll the page, / on another layout opens no search, a letter is left alone');
  t.eq(await s.ev('P.now.run.inputsSeen.at(-1).keys'), [26, 36, 90], 'and the game gets the places of the keys, whatever the layout writes');
  for (let i = 0; i < 6; i++) { await s.mouse('mouseWheel', 100, 100, { deltaX: 0, deltaY: -120, modifiers: i % 2 ? 8 : 0 }); await s.ev('T.advance(1000 / 60)'); }
  t.eq(await s.ev('P.now.run.inputsSeen.reduce((a, r) => a + r.wheel, 0)'), 6, 'six notches of the wheel at 120 pixels, three of them with Shift, are six notches');
  // the next run on the canvas that has the focus: the page hears it with the first frame
  await s.ev('P.now.host.destroy(); P.make(T.host.mountHost, { canvas: P.now.canvas }); 1');
  t.eq(await s.ev('(() => { const before = P.now.focus.length; T.advance(0); return [before, ...P.now.focus]; })()'), [0, true], 'a host on a canvas that has the focus already tells onFocus(true) with its first frame');
  await s.ev('P.end(); 1');

  // sound: not before the page was used, not with Escape (which browsers do not count), then at once; and nothing of it stays
  const sound = async (mount) => {
    await s.waitFor('!navigator.userActivation.isActive'); const out = [];                                // (the keys of the tests before wear off after some seconds)
    await s.ev(`Promise.resolve(${mount}).then((m) => { P.contexts.length = 0; P.make(m, { css: 'position:absolute;left:0;top:0;width:320px;height:180px', real: true, host: { sound: true } }); P.now.host.focus(); return P.frames(2); })`);
    await press(s, 'Escape', 'Escape', 27); out.push(await s.ev('P.contexts.length'));
    await s.key('keyDown', 'KeyW', 'w', 87, { text: 'w' }); await s.key('keyUp', 'KeyW', 'w', 87);
    await s.waitFor('P.contexts.some((c) => c.state === "running")'); out.push(await s.ev('P.contexts.length'));
    await s.ev('P.end(); 1'); await s.ev('P.frames(20)');
    out.push(await s.ev('P.contexts.filter((c) => c.state !== "closed").length')); return out;
  };
  t.eq(await sound('T.host.mountHost'), [0, 1, 0], 'sound: Escape does not open it, the next key does, and destroy() closes it');
  if (built) t.control((await sound(`T.faulty(['if (audio) { audio.close(); audio = null; }', 'audio = null;'], ['if (use && !use.isActive) return;', '']).then((m) => m.mountHost)`)).join() !== '0,1,0' ? ['left'] : [], 'a host that leaves its sound behind and opens it whenever');

  // what is wrong with the call is said in words
  const said = await s.ev(`(() => { const run = T.createFakeRun({}), c = document.createElement('canvas'), out = []; for (const f of [() => T.host.mountHost(null, run), () => T.host.mountHost('#c', run), () => T.host.mountHost(c), () => T.host.mountHost(c, run, { onfinish() {} }), () => T.host.mountHost(c, run, { onFinished() {} }), () => T.host.mountHost(c, run, { image: {} })]) try { f(); out.push('accepted'); } catch (e) { out.push(e.constructor.name + ' ' + e.message); } return out; })()`);
  t.ok(said.length === 6 && said.every((m) => m.startsWith('TypeError mountHost')) && said[3].includes("'onFinish'") && said[4].includes("'onFinish'") && said[5].includes("'images'"), 'a wrong canvas, a missing run and an option in the wrong letters are refused in words', JSON.stringify(said));
  await s.ev('T.canvas.style.display = ""; 1');
}

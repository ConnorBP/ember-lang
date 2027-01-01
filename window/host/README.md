# Ember Window browser host

`ember_window_host.mjs` runs a game of Ember Window in a `<canvas>`: WebGL2 drawing, fixed 60 Hz steps, mouse and keys, sound. It plays a
`Run` from `ember_window.mjs` and touches nothing the result depends on: the window size, the pixel ratio and the frame rate
decide only when a step is played and how the picture is made, never what a step sees.

## The page

```html
<canvas id="c" style="width:100vw;height:100vh"></canvas>
<script type="module">
  import { createEngine } from './ember_window.mjs';
  import { mountHost } from './ember_window_host.mjs';
  const engine = await createEngine({ module: await WebAssembly.compileStreaming(fetch('ember_window.wasm')) });
  const run = engine.start({ source, seed, sound: true });
  const host = mountHost(document.getElementById('c'), run, { images: { 'floor.png': img }, onFinish(end) { /* end.results, end.stateHash */ } });
  host.focus();
</script>
```

The size on the page is CSS; the host reads it and sets the drawing buffer to exactly that many device pixels, also after a resize, a zoom or a move to another screen. Border, padding,
transforms, a scrolled page and an iframe do no harm. A canvas without a size in CSS keeps the size of its `width` and `height` attributes (300 x 150 without them): the host writes that down in
its style (`contain`, `contain-intrinsic-size`, `aspect-ratio`), because the attributes are the drawing buffer's from then on. Browsers draw a ring round what has the focus; `outline: none` takes it away.

In the repository, `window/sample/` is a whole page (`node window/sample/serve.mjs`, then open the address it prints; `EW_DIST` names the folder of the built files).

## Options

See `ember_window_host.d.mts`: `images`, `onFinish`, `onError`, `onHidden`, `onFocus`, `onStep`, `sound`, `volume`, `filterModules`,
`borderColor`, `autoFocus`, and for tests `clock` and `pixelRatio`. Methods: `pause`, `resume`, `paused`, `setVolume`, `setMuted`, `focus`, `destroy`.
Also exported: `viewBox`, `toLogical`, `planFrame` (pure, tested in Node).

Callbacks may do what they like: when a game is over, `onFinish` can take the log, call `host.destroy()` and then `run.destroy()`, and start the next run
at once. After `host.destroy()` nothing is stepped, drawn or told any more. (Destroy the host first: a host whose run is gone tells `onError` so.) What a
callback throws is reported as the page's own error and does not stop the game. No callback but `onError` comes before the first picture: a canvas that has the focus already when the
host is mounted, or a run that was over, is told then.

Mounting and unmounting as often as you like is fine, on the same canvas or on a new one: `destroy()` gives back the listeners, the sound and, when the canvas has left the page, its WebGL context
(browsers keep about 16 of them a page). Several games may be on one page; the one with the focus gets the keys.

## Time

One step is 1/60 s. A frame plays as many steps as fit (at most 5; the rest of the time is dropped, so a slow machine slows the game and
skips no step). A frame within 0.2 ms of a whole step counts as one, so a 60 Hz screen never plays 0 or 2 steps by rounding. While the tab is
hidden nothing steps and the hidden time is not made up.

## Input

* Keys: a held key is in every step's record; a tap shorter than a step is in the first step after it. Key repeats change nothing. Losing the
  focus releases every key and button.
* Kept from the browser while the canvas has the focus: arrows, Space, PageUp/PageDown, Home, End, Backspace, `/` and `'` (by what the key means, so also the number pad without
  NumLock and `/` on other layouts), but never with Ctrl, Alt or Meta. Tab, F1 to F12 and every Ctrl/Meta shortcut stay the browser's. Escape goes to the game; in full screen the browser takes it too.
* Mouse: position in 1/8 view units from the middle of the view (in fit mode never beyond its edge, which is 4 times its width and height away); `mouseIn` says whether it
  is over the view itself. Buttons are left, right, middle, back and forward; while the canvas has the focus none of them leaves the page,
  scrolls it or opens a menu. A drag that leaves the canvas goes on until the button is up. A button that was down when the focus was lost, or the game was paused, counts when it is pressed anew, as a key does.
* Wheel: whole notches, up is positive, with Shift held too. A mouse wheel gives one for each notch at every zoom; a touchpad one for 100 px. Kept from the browser unless Ctrl or Meta is held (page zoom).

## Drawing

One instanced quad per draw command. Rects and frames snap to device pixels; discs, rings and lines are distance fields in the fragment
shader; sprites and the 3x5 font are texture arrays with sharp-bilinear sampling, so they stay crisp at every scale. The output is
premultiplied alpha. Fit mode scissors to the view and paints `borderColor` beside it. A lost WebGL context is made again from the run's
sprite definitions. If `@on_draw` traps, the host tells `onError` once for each place and goes on stepping.

## Sound

The console's audio player (`web/console/audio.js`) is wrapped by `wrap_audio.mjs` into `audio_player.gen.mjs` (generated, not committed; the
build, `window/tools/build_web.sh`, makes it first) and driven from the run's sound records after every step. The sound starts on the first key or click
(browsers allow no earlier; Escape does not count), or at once when the page calls `mountHost`, `focus()` or `resume()` from a click of its own, on a "Play" button say. Tunes with filter lines need `filterModules`, the URL of `filter_modules.js`.

## Tests

`node window/tests/host/run.mjs` (Node only) and `node window/tests/browser/run.mjs` (Chromium, `HS` names the binary; `EW_DIST` the built
files, and with it the built host is the one that is tested). Without `EW_DIST` the browser tests play the real core through
`tests/browser/bare_engine.mjs` over `build_window_web/ember_window.wasm`.

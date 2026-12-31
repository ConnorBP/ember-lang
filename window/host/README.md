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

The size on the page is CSS; the host reads it (ResizeObserver, device pixels) and sets the drawing buffer. `window/sample/` is a whole page
(`node window/sample/serve.mjs`, then open the address it prints; `EW_DIST` names the folder of the built files).

## Options

See `window/web/ember_window_host.d.ts`: `images`, `onFinish`, `onError`, `onHidden`, `onFocus`, `onStep`, `sound`, `volume`, `filterModules`,
`borderColor`, `autoFocus`, and for tests `clock` and `pixelRatio`. Methods: `pause`, `resume`, `paused`, `setVolume`, `setMuted`, `focus`, `destroy`.
Also exported: `viewBox`, `toLogical`, `planFrame` (pure, tested in Node).

Callbacks may do what they like: when a game is over, `onFinish` can take the log, call `host.destroy()` and then `run.destroy()`, and start the next run
at once. After `host.destroy()` nothing is stepped, drawn or told any more. (Destroy the host first: a host whose run is gone tells `onError` so.) What a
callback throws is reported as the page's own error and does not stop the game.

## Time

One step is 1/60 s. A frame plays as many steps as fit (at most 5; the rest of the time is dropped, so a slow machine slows the game and
skips no step). A frame within 0.2 ms of a whole step counts as one, so a 60 Hz screen never plays 0 or 2 steps by rounding. While the tab is
hidden nothing steps and the hidden time is not made up.

## Input

* Keys: a held key is in every step's record; a tap shorter than a step is in the first step after it. Key repeats change nothing. Losing the
  focus releases every key and button.
* Kept from the browser while the canvas has the focus: arrows, Space, PageUp/PageDown, Home, End, Backspace, `/` and `'`, but never with
  Ctrl, Alt or Meta. Tab, F1 to F12 and every Ctrl/Meta shortcut stay the browser's.
* Mouse: position in 1/8 view units from the middle of the view (clamped to the view's size times 4 in fit mode); `mouseIn` says whether it
  is over the view itself. Buttons are left, right, middle, back and forward. The context menu is kept away while the canvas has the focus.
* Wheel: whole notches (100 px, 3 lines or one page each), up is positive; kept from the browser unless Ctrl or Meta is held (page zoom).

## Drawing

One instanced quad per draw command. Rects and frames snap to device pixels; discs, rings and lines are distance fields in the fragment
shader; sprites and the 3x5 font are texture arrays with sharp-bilinear sampling, so they stay crisp at every scale. The output is
premultiplied alpha. Fit mode scissors to the view and paints `borderColor` beside it. A lost WebGL context is made again from the run's
sprite definitions. If `@on_draw` traps, the host tells `onError` once for each place and goes on stepping.

## Sound

The console's audio player (`web/console/audio.js`) is wrapped by `wrap_audio.mjs` into `audio_player.gen.mjs` (generated, not committed; the
build, `window/tools/build_web.sh`, makes it first) and driven from the run's sound records after every step. The sound starts on the first key or click
(browsers allow no earlier). Tunes with filter lines need `filterModules`, the URL of `filter_modules.js`.

## Tests

`node window/tests/host/run.mjs` (Node only) and `node window/tests/browser/run.mjs` (Chromium, `HS` names the binary; `EW_DIST` the built
files, and with it the built host is the one that is tested). Without `EW_DIST` the browser tests play the real core through
`tests/browser/bare_engine.mjs` over `build_window_web/ember_window.wasm`.

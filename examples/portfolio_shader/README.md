# Noir Dusk — Ember Lang Portfolio Background

A painterly neo-noir sunset background written in **pure Ember Lang** (`@shader`), inspired by Cairnlight's palette-locked luminance pipeline, `clouds.ember`'s layered noise skies, and `lagoon.ember`'s bent water reflections and crest glints.

It ships with a tiny, zero-dependency **WebGL2 website background runtime** (`noir_bg_runtime.js`) that runs the verbatim GLSL ES 3.00 fragment shader emitted by Ember's own compiler (`shader_glsl.cpp`), plus full Ember Pocket cart compatibility.

## Files

| File | Purpose |
|---|---|
| `neo_noir_sunset.ember` | Source `@shader` cart (works in Ember Pocket at `160x144` and compiles to GLSL ES 3.00 for the web). |
| `build_glsl.cjs` | Compiles `neo_noir_sunset.ember` via `web/console/ember_console.js` and writes `neo_noir_shader.generated.js` (`--check` verifies freshness). |
| `neo_noir_shader.generated.js` | Generated verbatim GLSL ES 3.00 shader, uniform list, and 4 curated 16-color mood palettes (`dusk`, `rain`, `rose`, `dawn`). |
| `noir_bg_runtime.js` | Standalone WebGL2 portfolio background runtime (Pass 1 Ember shader + Pass 2 palette lookup, dusk bloom, vignette, scrim, Canvas 2D fallback). |
| `index.html` | Live portfolio preview page with mood switcher (`1`–`4`), pixel scale, scrim slider, clean-canvas toggle, and copyable embed snippet. |

## Quick Embed (3 Lines)

Copy `neo_noir_shader.generated.js` and `noir_bg_runtime.js` to your site's static assets folder, then add:

```html
<div id="noir-bg" style="position:fixed;inset:0;z-index:-1;"></div>
<script src="neo_noir_shader.generated.js"></script>
<script src="noir_bg_runtime.js"></script>
<script>
  const bg = EmberNoirBG.mount('#noir-bg', {
    mood: 'dusk',         // 'dusk' | 'rain' | 'rose' | 'dawn'
    pixelScale: 3,        // painterly pixel block size (1..8 CSS px)
    interactive: true,    // pointer parallax, water wake, click/tap ripples + shooting star
    scrollParallax: 0.22, // gentle horizon shift with page scroll
    bloom: 0.38,          // soft dusk glow on bright amber/cream/cyan pixels
    vignette: 0.32,       // radial edge darkening for readable typography
    scrim: 0.08           // optional overall dimming (0..0.85)
  });
</script>
```

### Runtime API

- `bg.setMood('dusk' | 'rain' | 'rose' | 'dawn')` — smoothly cross-fades the 16-color mood palette.
- `bg.pulse(nx, ny)` — drops an expanding ripple on the harbour water and launches a shooting star across the dusk sky (`nx`, `ny` normalized `0..1`).
- `bg.setOptions({ pixelScale, bloom, vignette, scrim, scrollParallax, interactive, calm })` — updates settings live.
- `bg.pause()` / `bg.resume()` / `bg.destroy()` — full lifecycle cleanup (auto-pauses on `visibilitychange` and `IntersectionObserver` out-of-view; respects `prefers-reduced-motion`).

## Controls in Ember Pocket

Load `neo_noir_sunset.ember` directly in the Ember Pocket IDE:
- **D-pad / stick:** steer the sunset parallax and twilight cursor glow.
- **A:** drop a water ripple and launch a shooting star.
- **B:** cycle through all 4 mood palettes (`dusk`, `rain`, `rose`, `dawn`).

## Rebuilding After Editing `neo_noir_sunset.ember`

```bash
node examples/portfolio_shader/build_glsl.cjs
node examples/portfolio_shader/build_glsl.cjs --check
```

## Preview Locally

Serve the folder with any static server (e.g. `python3 -m http.server 8000` in `examples/portfolio_shader/`) and open `http://localhost:8000/`.

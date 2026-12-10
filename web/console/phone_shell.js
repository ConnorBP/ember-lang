/* EP.Phone: the phone shell. Below 600 px wide (or a coarse-pointer landscape phone) the page is a single screen with no page scroll:
 * the console fills it, the code editor is a sheet that slides over it, and the panels and the menu open as sheets.
 * Phones that are tall enough get a bottom bar (chrome "bar"); the rest get no bars and a floating Code button (chrome "float").
 * This part is the pure rules (vm-loadable, no DOM at load), tested in console/tests/phone_shell_test.cjs. */
(function () {
  'use strict';
  const EP = (window.EP = window.EP || {});

  const T = {
    PORTRAIT_MAX_W: 599,
    LANDSCAPE_MAX_H: 499,
    SHELL_RATIO: 1.5846,          // shell height over width, measured at 288 to 418 px wide
    SHELL_MARGIN: 6,
    SELECT_BOTTOM: 0.9876,        // the lowest pad control (SELECT) ends at this fraction of the shell's height
    BAR_H: 58,
    MIN_GAP: 40,                  // px from SELECT's bottom edge to the bar; its tap zone reaches 14 px past the edge
    GAP_HYSTERESIS: 8,            // a bar already shown stays until the gap drops this far under MIN_GAP
    MIN_SHELL_W: 300,
    FAB_H: 48,
    FAB_MARGIN: 12,
    FAB_GAP: 8,
    FAB_SIDE: 128                 // free width beside the shell that fits the floating button (landscape)
  };
  T.FAB_BAND = T.FAB_H + T.FAB_MARGIN + T.FAB_GAP;

  const NO_INSETS = { t: 0, r: 0, b: 0, l: 0 };

  function appMode(w, h, coarse) {
    return w <= T.PORTRAIT_MAX_W || (!!coarse && w > h && h <= T.LANDSCAPE_MAX_H);
  }

  function fit(areaW, areaH) {
    return Math.max(0, Math.min(areaW - 2 * T.SHELL_MARGIN, (areaH - 2 * T.SHELL_MARGIN) / T.SHELL_RATIO));
  }

  // w x h: the layout viewport; ins: safe-area insets; prev: the chrome shown now (gives the bar its hysteresis).
  // sw: the shell's width. padBottom: height kept free under the shell inside the console area (the floating button's band).
  function layout(w, h, ins, prev) {
    ins = ins || NO_INSETS;
    const availW = w - ins.l - ins.r, availH = h - ins.t - ins.b;
    if (w <= h) {
      const areaH = availH - T.BAR_H, sw = fit(availW, areaH), shellH = sw * T.SHELL_RATIO;
      const gap = (areaH - shellH) / 2 + (1 - T.SELECT_BOTTOM) * shellH;
      if (sw >= T.MIN_SHELL_W && gap >= T.MIN_GAP - (prev === 'bar' ? T.GAP_HYSTERESIS : 0)) {
        return { chrome: 'bar', sw: sw, gap: gap, barH: T.BAR_H, padBottom: 0, place: 'above' };
      }
    }
    const swSide = fit(availW, availH);
    if ((availW - swSide) / 2 >= T.FAB_SIDE) return { chrome: 'float', sw: swSide, gap: 0, barH: 0, padBottom: 0, place: 'side' };
    return { chrome: 'float', sw: fit(availW, availH - T.FAB_BAND), gap: 0, barH: 0, padBottom: T.FAB_BAND, place: 'below' };
  }

  EP.Phone = { T: T, appMode: appMode, layout: layout };
})();

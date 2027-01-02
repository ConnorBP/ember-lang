/* page_first.js: what the page decides before its first picture. It stands in the head of index.html, before the style sheets, and waits for nobody.
 * ASCII only. */
(function () {
  'use strict';
  // A phone has the phone's page from its first picture on: html.ph-soon (console.css). The rule is appMode() of phone_shell.js, which takes over when it runs (html.ph);
  // phone_shell_test.cjs holds the two together. A frame in another page is no phone page.
  var w = window.innerWidth, h = window.innerHeight;
  var framed = /[?&]embed(=(1|true|yes|on))?(&|$)/i.test(location.search);
  if (!framed && (w <= 599 || (w > h && h <= 499 && window.matchMedia('(pointer: coarse)').matches))) document.documentElement.classList.add('ph-soon');

  // LOADING says how far it is when it takes longer than two seconds: what has arrived of about ALL bytes (the whole load, packed), and what has come since at the same
  // speed. A guess: it only goes up, and never past 95.
  var ALL = 2300000, most = 0, line = null;
  var timer = setInterval(function () {
    var o = document.getElementById('ovLoading'), now = performance.now(), got = 0, last = 0;
    if (!o) return;
    if (o.hidden) { clearInterval(timer); if (line) line.remove(); return; }
    if (now < 2000) return;
    performance.getEntriesByType('resource').forEach(function (e) { if (e.responseEnd > 0) { got += e.encodedBodySize || 0; last = Math.max(last, e.responseEnd); } });
    if (!got) return;
    most = Math.max(most, Math.min(95, Math.floor((got + Math.min(got / last * (now - last), ALL * 0.8)) / ALL * 20) * 5));
    if (!line) { line = document.createElement('span'); line.className = 'ov-far'; line.setAttribute('aria-hidden', 'true'); o.appendChild(line); }
    line.textContent = most + '%';
  }, 250);
})();

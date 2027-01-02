/* page_first.js: what the page decides before its first picture. It stands in the head of index.html, before the style sheets, and waits for nobody.
 * ASCII only. */
(function () {
  'use strict';
  // A phone has the phone's page from its first picture on: html.ph-soon (console.css). The rule is appMode() of phone_shell.js, which takes over when it runs (html.ph);
  // phone_shell_test.cjs holds the two together. A frame in another page is no phone page.
  var w = window.innerWidth, h = window.innerHeight;
  var framed = /[?&]embed(=(1|true|yes|on))?(&|$)/i.test(location.search);
  if (!framed && (w <= 599 || (w > h && h <= 499 && window.matchMedia('(pointer: coarse)').matches))) document.documentElement.classList.add('ph-soon');
})();

// blob_pacer.js - when the page may start a write of a cart's big save (blob slot). One write waits per slot (a newer save of the cart replaces the one that has not been
// taken yet, in the core), a started write is followed by a gap before the next start of the same slot, and nothing starts while the slot's last write is still running.
// A forced take (the page is hidden or closing) ignores the gap and the running write. Pure rules, no storage; app.js (blobPoll) uses it, console/tests/blob_pacer_test.cjs checks it.
(function (root) {
  'use strict';
  const GAP_MS = 1000, SLOTS = 16;
  function create(gapMs) {
    const gap = gapMs == null ? GAP_MS : gapMs;
    const busy = [], next = [];
    for (let s = 0; s < SLOTS; s++) { busy.push(0); next.push(-Infinity); }
    return {
      // may the pending bytes of this slot be taken and written now?
      mayStart: function (slot, now, force) { return !!force || (busy[slot] === 0 && now >= next[slot]); },
      started: function (slot, now) { busy[slot]++; next[slot] = now + gap; },
      finished: function (slot) { if (busy[slot] > 0) busy[slot]--; },
      busy: function (slot) { return busy[slot] > 0; },
      reset: function () { for (let s = 0; s < SLOTS; s++) { busy[s] = 0; next[s] = -Infinity; } }
    };
  }
  const api = { create: create, GAP_MS: GAP_MS };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.EmberBlobPacer = api;
})(typeof window !== 'undefined' ? window : this);

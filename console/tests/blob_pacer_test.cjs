#!/usr/bin/env node
// blob_pacer_test.cjs <REPO>
// web/console/blob_pacer.js: the rules for starting writes of a cart's big saves (a gap between starts of one slot, nothing while the slot's last write runs, a forced take
// for a page that is going away), and the wiring in app.js and index.html. Node only.
'use strict';
const path = require('path');
const fs = require('fs');
const REPO = path.resolve(process.argv[2] || '.');
const P = require(path.join(REPO, 'web', 'console', 'blob_pacer.js'));
let failures = 0;
function check(c, what) { if (!c) { failures++; console.log('FAIL ' + what); } else console.log('ok   ' + what); }

// a cart that saves every tick (60 a second) for 10 seconds, writes taking 30 ms
{
  const p = P.create();
  let starts = 0, running = null;
  for (let tick = 0; tick < 600; tick++) {
    const now = tick * 1000 / 60;
    if (running !== null && now >= running) { p.finished(0); running = null; }
    if (p.mayStart(0, now, false)) { p.started(0, now); starts++; running = now + 30; }
  }
  check(starts >= 9 && starts <= 11, 'a save every tick starts about one write a second (' + starts + ' in 10 s)');
}
{
  const p = P.create();
  p.started(1, 0);
  check(!p.mayStart(1, 500, false), 'no start inside the gap');
  check(p.mayStart(2, 500, false), 'another slot is not held');
  check(!p.mayStart(1, 1500, false), 'no start after the gap while the last write still runs');
  p.finished(1);
  check(p.mayStart(1, 1500, false), 'start after the gap once the write is done');
  check(P.create().mayStart(3, 0, false), 'the first save starts at once');
}
{
  const p = P.create();
  p.started(0, 0);
  check(p.mayStart(0, 10, true), 'a forced take ignores the gap and the running write');
}
{
  const app = fs.readFileSync(path.join(REPO, 'web', 'console', 'app.js'), 'utf8');
  const html = fs.readFileSync(path.join(REPO, 'web', 'console', 'index.html'), 'utf8');
  check(/<script src="blob_pacer\.js"><\/script>/.test(html), 'index.html loads blob_pacer.js');
  check(/mayStart\(s, now, force\)/.test(app), 'blobPoll asks the pacer');
  check(/blobPoll\(true\)/.test(app), 'blobLeave takes at once');
  check(!/safe\(blobPoll\)/.test(app), 'the tick loop does not pass a force argument');
}
if (failures) { console.log('blob_pacer_test: FAIL (' + failures + ')'); process.exit(1); }
console.log('blob_pacer_test: PASS');

// node window/tests/host/run.mjs - the tests of the browser host that need no browser (T4, T5 and the pure parts). Exit code 0 or 1; the last line says how many passed.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { suite } from './check.mjs';
import { mouseProblems, halfPixelOff, boxProblems, planProblems, noCap, noTolerance, viewBox, toLogical, planFrame, simulate, paceProblems } from './view_test.mjs';
import { inputTests } from './input_test.mjs';
import { placeTests } from './place_test.mjs';
import { structureTests, importProblem, importTrapFinds } from './structure_test.mjs';
import { standinTests } from './standin_test.mjs';
import { fontTests } from './font_test.mjs';
import { serveTests } from './serve_test.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
await import('../../host/wrap_audio.mjs').then(async (m) => { const text = fs.readFileSync(path.join(here, '../../../web/console/audio.js'), 'utf8'); fs.writeFileSync(path.join(here, '../../host/audio_player.gen.mjs'), m.wrap(text)); });

const s = suite('host (Node)');
s.eq(mouseProblems(toLogical), [], 'T4 the mouse at corners, middle and borders, 7 sizes, both modes');
s.control(mouseProblems(halfPixelOff(toLogical)), 'T4 a mouse moved by half a pixel');
s.eq(boxProblems(), [], 'viewBox: fit in the middle, expand fills the window');
s.eq(planProblems(planFrame), [], 'planFrame: whole steps at 30 to 240 Hz, at most 5, no beat at 60 Hz');
s.control(planProblems(noCap(planFrame)), 'planFrame without the cap of 5');
s.control(planProblems(noTolerance), 'planFrame without the tolerance round a step (60 Hz beats)');
s.eq(paceProblems(planFrame), [], 'planFrame: at 20 to 500 pictures a second a game never runs more than 1.3 % faster than the clock');
s.control(paceProblems((carry, elapsed) => planFrame(carry, elapsed * 1.03)), 'a game that runs 3 % too fast');
inputTests(s);
placeTests(s);
structureTests(s);
s.eq(await importProblem(), ['mountHost', 'planFrame', 'toLogical', 'viewBox'], 'the entry imports in Node with no window, document or navigator, and exports its four names');
s.control(importTrapFinds(), 'the import check: code that reads window at import time');
standinTests(s);
await fontTests(s);
await serveTests(s);
const ok = s.done(process.env.EW_DIST ? 'real engine' : 'stand-in run');
process.exit(ok ? 0 : 1);

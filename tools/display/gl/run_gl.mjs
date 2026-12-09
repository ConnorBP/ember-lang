// node run_gl.mjs : drives ../proto/index.html in chrome-headless-shell over CDP (port 9533), dumps readPixels of
// the jobs below into out/, and screenshots the page at dpr 1, 2 and 3. HS = the headless shell binary.
import { launch, sleep } from './cdp.mjs';
import fs from 'node:fs';
import path from 'node:path';
const here = path.dirname(new URL(import.meta.url).pathname);
const fin = path.dirname(here);
const out = path.join(here, 'out');
fs.rmSync(out, { recursive: true, force: true }); fs.mkdirSync(out, { recursive: true });
fs.mkdirSync(path.join(fin, 'out'), { recursive: true });
const PORT = 9533;
const b = await launch(path.join(here, '.profile'), PORT);
const report = { jobs: [], shots: [], logs: [] };
try {
  await b.nav('file://' + path.join(fin, 'proto', 'index.html'));
  await sleep(300);
  const jobs = [
    { frame: 'home_night', look: 'soft', level: 100, s: 6 }, { frame: 'home_night', look: 'crisp', level: 100, s: 6 },
    { frame: 'home_night', look: 'glow', level: 100, s: 6 }, { frame: 'home_night_raw', look: 'soft', level: 30, s: 6, plane: true },
    { frame: 'home_night_raw', look: 'glow', level: 60, s: 6 }, { frame: 'last_ember_a', look: 'glow', level: 100, s: 6 },
    { frame: 'hello', look: 'soft', level: 100, s: 6 }, { frame: 'last_ember_a', look: 'soft', level: 100, s: 3 },
    { frame: 'home_night', look: 'soft', level: 100, s: 4 }, { frame: 'home_day', look: 'soft', level: 100, s: 7 },
    { frame: 'home_night_raw', look: 'soft', level: 30, s: 6, fx: false }, { frame: 'home_night_raw', look: 'glow', level: 30, s: 4, fx: false, plane: true },
    { frame: 'hello', look: 'soft', level: 100, s: 2, fx: false },
    { frame: 'home_night', look: 'soft', level: 100, s: 6, today: true }, { frame: 'last_ember_a', look: 'soft', level: 100, s: 4, today: true },
  ];
  for (const j of jobs) {
    const o = JSON.parse(await b.ev('JSON.stringify(EPTEST.render(' + JSON.stringify(j) + '))'));
    const tag = [j.frame, j.today ? 'today' : j.look, 'L' + j.level, 's' + j.s, j.fx === false ? 'fxoff' : 'fx', j.plane ? 'plane' : ''].filter(Boolean).join('__');
    fs.writeFileSync(path.join(out, tag + '.rgb'), Buffer.from(o.rgb, 'base64'));
    fs.writeFileSync(path.join(out, tag + '.lut'), Buffer.from(o.lut, 'base64'));
    report.jobs.push(Object.assign({ tag, w: o.w, h: o.h }, j, { status: o.status }));
    console.log(tag, o.w + 'x' + o.h, JSON.stringify(o.status));
  }
  for (const dpr of [1, 2, 3]) {
    await b.send('Emulation.setDeviceMetricsOverride', { width: 1280, height: 800, deviceScaleFactor: dpr, mobile: false });
    await b.nav('file://' + path.join(fin, 'proto', 'index.html'));
    await sleep(400);
    await b.ev("EPTEST.set({frame: 'home_night', look: 'soft'})");
    await sleep(300);
    const last = await b.ev('JSON.stringify(window.EP_LAST)');
    const info = await b.ev("document.getElementById('info').textContent");
    const file = path.join(fin, 'out', dpr === 1 ? 'proto_shot.png' : 'proto_shot_dpr' + dpr + '.png');
    await b.shot(file);
    report.shots.push({ dpr, file, last: JSON.parse(last), info });
    console.log('dpr', dpr, last, info.replace(/\n/g, ' | '));
  }
  // the phone layout at dpr 3, 375 x 812
  await b.send('Emulation.setDeviceMetricsOverride', { width: 375, height: 812, deviceScaleFactor: 3, mobile: true });
  await b.nav('file://' + path.join(fin, 'proto', 'index.html'));
  await sleep(400);
  await b.ev("EPTEST.set({frame: 'last_ember_a', look: 'soft'})");
  await sleep(300);
  report.shots.push({ dpr: 3, phone: true, last: JSON.parse(await b.ev('JSON.stringify(window.EP_LAST)')) });
  await b.shot(path.join(out, 'proto_phone.png'));
  console.log('phone', JSON.stringify(report.shots[report.shots.length - 1]));
  report.logs = b.logs();
  console.log('console:', report.logs.length ? report.logs.join('\n') : '(empty)');
} finally {
  fs.writeFileSync(path.join(out, 'report.json'), JSON.stringify(report, null, 1));
  b.close();
}

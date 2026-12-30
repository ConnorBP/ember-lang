'use strict';
// handheld_scores_test.cjs BIN REPO: the scoreboard of a bundled game that lies as a file beside the program, as in every handheld package.
// A local server counts what the program asks for. The same text as the built-in game keeps its board; a changed file under the same name
// has none; the built-in game itself has one.
const fs = require('fs'), os = require('os'), path = require('path'), http = require('http');
const { spawn } = require('child_process');
const [bin, repo] = process.argv.slice(2).map((p) => path.resolve(p));
// One game that had its board from the start (cinder_run) and the games whose boards came later: each is run the three ways.
// HANDHELD_SCORES_GAMES=a,b narrows a development run. The title SELECT of each opens its board.
const GAMES = (process.env.HANDHELD_SCORES_GAMES || 'cinder_run,ember_pong,glasskey_hall,tidewatch').split(',');
let GAME = GAMES[0];
let text = null;
let asked = [];
const server = http.createServer((q, r) => {
  asked.push(q.method + ' ' + q.url);
  r.writeHead(200, { 'content-type': 'application/json' });
  r.end(JSON.stringify(q.url.includes('/leaderboards/') ? { ok: true, slug: GAME, board: 'main', entries: [] } : { format: 'ember-pocket-market', api_version: 1, carts: [] }));
});
function run(port, dir) {
  return new Promise((done, fail) => {
    const saves = fs.mkdtempSync(path.join(os.tmpdir(), 'ember_scores_s.'));
    // SELECT on the title opens the global scores, when there is a board
    const a = ['--headless', '--saves-dir', saves, '--market-url', `http://127.0.0.1:${port}/api/v1`, '--cart', GAME, '--seed', '42', '--ticks', '400', '--input', '100:128,104:0'];
    if (dir) a.push('--scripts-dir', dir);
    asked = [];
    const p = spawn(bin, a, { cwd: saves, env: Object.assign({}, process.env, { HOME: saves }) });
    let out = '';
    p.stdout.on('data', (d) => { out += d; }); p.stderr.on('data', (d) => { out += d; });
    const timer = setTimeout(() => p.kill('SIGKILL'), 60000);
    p.on('exit', (code) => { clearTimeout(timer); code === 0 && out.includes('DONE cart=' + GAME) ? done(asked.filter((x) => x.includes('/leaderboards/' + GAME)).length) : fail(new Error(`rc ${code}\n${out}`)); });
  });
}
const folder = (data) => { const d = fs.mkdtempSync(path.join(os.tmpdir(), 'ember_scores_c.')); fs.writeFileSync(path.join(d, GAME + '.ember'), data); return d; };
server.listen(0, '127.0.0.1', async () => {
  let bad = 0;
  const check = (ok, what) => { console.log((ok ? '  ok  ' : 'FAIL  ') + what); if (!ok) bad++; };
  try {
    const port = server.address().port;
    for (const g of GAMES) {
      GAME = g;
      text = fs.readFileSync(path.join(repo, 'console', 'carts', GAME + '.ember'));
      check(await run(port, null) > 0, GAME + ': the built-in game asks for its scoreboard');
      check(await run(port, folder(text)) > 0, GAME + ': the same game as a file beside the program asks for its scoreboard');
      check(await run(port, folder(Buffer.concat([text, Buffer.from('// changed\n')]))) === 0, GAME + ': a changed file under the same name has no scoreboard');
    }
    // the control: a game whose board is still dark (the par is not measured) asks for nothing, so the test can tell a board from none
    GAME = 'ember_brawl';
    text = fs.readFileSync(path.join(repo, 'console', 'carts', GAME + '.ember'));
    check(await run(port, null) === 0, GAME + ': control: a game with its board dark asks for no scoreboard');
  } catch (e) { console.log('FAIL  ' + e.message); bad++; }
  server.close();
  console.log(bad ? 'handheld_scores_test: FAIL' : 'handheld_scores_test: PASS');
  process.exit(bad ? 1 : 0);
});

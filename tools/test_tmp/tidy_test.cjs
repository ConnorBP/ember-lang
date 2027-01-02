'use strict';
// Test of tidy.cjs: a scratch folder with links to a folder outside it is taken away without touching
// the outside folder; "/", an empty path, the home folder and anything not directly under the temp
// directory are refused; a passing child removes its folder, a failing one and EMBER_KEEP_TMP=1 keep it.
const fs = require('fs'), os = require('os'), path = require('path');
const { spawnSync } = require('child_process');
const tidy = require('./tidy.cjs');

let fails = 0;
const check = (c, what) => { if (!c) { console.log('FAIL ' + what); fails++; } };
const exists = (p) => { try { fs.lstatSync(p); return true; } catch (e) { return false; } };
const mine = [];  // folders of this test, made by tidy.mk and removed by it at the end

const outside = tidy.mk('tidy_outside-');
fs.writeFileSync(path.join(outside, 'precious.txt'), 'keep me');
fs.mkdirSync(path.join(outside, 'sub')); fs.writeFileSync(path.join(outside, 'sub', 'deep.txt'), 'keep me too');

function fixture(where) {
  fs.writeFileSync(path.join(where, 'a.txt'), 'a');
  fs.mkdirSync(path.join(where, 'd', 'e'), { recursive: true });
  fs.writeFileSync(path.join(where, 'd', 'e', 'f.txt'), 'f');
  fs.symlinkSync(outside, path.join(where, 'link_to_dir'));
  fs.symlinkSync(path.join(outside, 'precious.txt'), path.join(where, 'd', 'link_to_file'));
  fs.symlinkSync('/nonexistent/nowhere', path.join(where, 'dangling'));
  fs.mkdirSync(path.join(where, 'ro')); fs.writeFileSync(path.join(where, 'ro', 'x'), 'x'); fs.chmodSync(path.join(where, 'ro'), 0o500);
}

// refusals
check(tidy.refusal('') !== null, 'empty refused');
check(tidy.refusal('/') !== null, '/ refused');
check(tidy.refusal(os.homedir()) !== null, 'home refused');
check(tidy.refusal(tidy.tmpRoot()) !== null, 'the temp directory itself refused');
check(tidy.remove('') === false && tidy.remove('/') === false && exists('/etc'), 'remove of "" and / does nothing');
check(tidy.remove(os.homedir()) === false && exists(os.homedir()), 'remove of home does nothing');
const nested = tidy.mk('tidy_nested-'); fs.mkdirSync(path.join(nested, 'inner'));
check(tidy.refusal(path.join(nested, 'inner')) !== null, 'a folder one level deeper refused');
check(tidy.refusal(path.join(nested, '..', path.basename(nested), 'inner')) !== null, 'a path with .. that lands deeper refused');
fs.symlinkSync(outside, path.join(tidy.tmpRoot(), 'tidy_lnk-' + process.pid));
check(tidy.refusal(path.join(tidy.tmpRoot(), 'tidy_lnk-' + process.pid)) !== null, 'a link (even directly under the temp directory) refused');
fs.unlinkSync(path.join(tidy.tmpRoot(), 'tidy_lnk-' + process.pid));
let threw = false; try { tidy.adopt('/'); } catch (e) { threw = true; } check(threw, 'adopt("/") throws');

// removal next to links
const scratch = tidy.mk('tidy_scratch-'); fixture(scratch);
check(tidy.remove(scratch), 'remove works on the fixture');
check(!exists(scratch), 'the scratch folder is gone');
check(exists(path.join(outside, 'precious.txt')) && exists(path.join(outside, 'sub', 'deep.txt')), 'the folder behind the links is untouched');

// control: a remover that follows links empties the outside folder, so the fixture shows it
function wrongRemove(dir) {
  for (const n of fs.readdirSync(dir)) {
    const p = path.join(dir, n); let st; try { st = fs.statSync(p); } catch (e) { continue; }
    if (st.isDirectory()) { wrongRemove(p); try { fs.rmdirSync(p); } catch (e) { /* a link to a folder */ } } else fs.unlinkSync(p);
  }
}
const wrongOut = tidy.mk('tidy_wrong_out-'); fs.writeFileSync(path.join(wrongOut, 'precious.txt'), 'x');
const wrongScratch = tidy.mk('tidy_wrong_scratch-'); fs.symlinkSync(wrongOut, path.join(wrongScratch, 'link_to_dir'));
wrongRemove(wrongScratch);
check(!exists(path.join(wrongOut, 'precious.txt')), 'control: a link-following remover is caught by this fixture');

// children: pass removes, fail keeps, EMBER_KEEP_TMP keeps
function child(code, env) {
  const src = "const t=require(" + JSON.stringify(path.join(__dirname, 'tidy.cjs')) + ");const d=t.mk('tidy_child-');" +
    "require('fs').writeFileSync(d+'/f','x');console.log('DIR '+d);" + code;
  const r = spawnSync(process.execPath, ['-e', src], { encoding: 'utf8', env: { ...process.env, EMBER_KEEP_TMP: '', ...env } });
  const m = /^DIR (.*)$/m.exec(r.stdout || '');
  return { dir: m && m[1], err: r.stderr || '', rc: r.status };
}
let c = child('', {});
check(c.rc === 0 && c.dir && !exists(c.dir), 'a passing child leaves nothing');
c = child('process.exit(1);', {});
check(c.rc === 1 && exists(c.dir) && c.err.includes(c.dir), 'a failing child keeps its folder and prints the path'); if (c.dir) { tidy.adopt(c.dir); }
c = child('process.exitCode = 2;', {});
check(c.rc === 2 && exists(c.dir) && c.err.includes(c.dir), 'exitCode 2 keeps the folder'); if (c.dir) { tidy.adopt(c.dir); }
c = child('throw new Error("x");', {});
check(c.rc !== 0 && exists(c.dir), 'an uncaught error keeps the folder'); if (c.dir) { tidy.adopt(c.dir); }
c = child('', { EMBER_KEEP_TMP: '1' });
check(c.rc === 0 && exists(c.dir) && c.err.includes(c.dir), 'EMBER_KEEP_TMP=1 keeps the folder of a passing child'); if (c.dir) { tidy.adopt(c.dir); }

process.exitCode = fails ? 1 : 0;
if (!fails) console.log('tidy_test.cjs PASS');

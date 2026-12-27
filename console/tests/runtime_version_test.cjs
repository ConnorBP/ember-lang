'use strict';
// runtime_version_test.cjs <REPO>
// The console's version lives in three places that must agree: the core (console/core/ember_console.hpp), the Market's signing tool (tools/market/crypto.cjs) and the
// Market's server (functions/api/v1/[[route]].js). Each holds a text ("1.3.0") and a code (10300). A cart that asks for a newer console than the one it runs on
// is refused (console_bootloader_test); a copy left behind would let the server and the console disagree about which games the console may take.
const fs = require('fs');
const path = require('path');
const repo = path.resolve(process.argv[2] || '.');
let fails = 0, checks = 0;
function check(ok, what) { checks++; if (!ok) { fails++; console.log('FAIL ' + what); } }
function control(caught, what) { checks++; if (caught) console.log('control ' + what + ': caught'); else { fails++; console.log('FAIL control not caught: ' + what); } }

function copies(texts) {
  const h = texts.hpp, c = texts.crypto, r = texts.route;
  const get = (t, re) => { const m = re.exec(t); return m ? m[1] : null; };
  const major = get(h, /#define EMBER_POCKET_VERSION_MAJOR (\d+)/), minor = get(h, /#define EMBER_POCKET_VERSION_MINOR (\d+)/), patch = get(h, /#define EMBER_POCKET_VERSION_PATCH (\d+)/);
  const str = get(h, /kRuntimeVersionStr = "([0-9.]+)"/);
  const out = [];
  if (major === null || minor === null || patch === null || str === null) return null;
  out.push(['ember_console.hpp text', str], ['ember_console.hpp numbers', major + '.' + minor + '.' + patch]);
  out.push(['crypto.cjs text', get(c, /RUNTIME_VERSION_STR = '([0-9.]+)'/)], ['route text', get(r, /RUNTIME_VERSION_STR = '([0-9.]+)'/)]);
  const code = (+major) * 10000 + (+minor) * 100 + (+patch);
  const cc = get(c, /RUNTIME_VERSION_CODE = (\d+)/), rc = get(r, /RUNTIME_VERSION_CODE = (\d+)/);
  return { texts: out, codes: [['crypto.cjs code', cc], ['route code', rc]], code: code, want: str };
}
function agree(texts) {
  const c = copies(texts);
  if (!c) return false;
  for (const [, v] of c.texts) if (v !== c.want) return false;
  for (const [, v] of c.codes) if (+v !== c.code) return false;
  return true;
}

const read = (p) => fs.readFileSync(path.join(repo, p), 'utf8');
const texts = { hpp: read('console/core/ember_console.hpp'), crypto: read('tools/market/crypto.cjs'), route: read('functions/api/v1/[[route]].js') };
check(agree(texts), 'every copy of the console version (the core, the signing tool, the Market server) is the same text and the same code');
const c = copies(texts);
check(c && c.want === '1.3.0' && c.code === 10300, 'the console is 1.3.0 (code 10300)');
// no cart of the repository asks for a console newer than this one
let worst = 0;
for (const f of fs.readdirSync(path.join(repo, 'console', 'carts')).filter((n) => n.endsWith('.ember'))) {
  const m = /^\/\/ @cart\.min_runtime_version:\s*(\d+)/m.exec(fs.readFileSync(path.join(repo, 'console', 'carts', f), 'utf8'));
  if (m) worst = Math.max(worst, +m[1]);
}
check(c && worst <= c.code, 'no bundled game asks for a console newer than ' + (c && c.want) + ' (the most asked: ' + worst + ')');
// the controls: one copy left at 1.2.0 (the text of any one, or a code)
control(!agree({ hpp: texts.hpp, crypto: texts.crypto.replace("RUNTIME_VERSION_STR = '1.3.0'", "RUNTIME_VERSION_STR = '1.2.0'"), route: texts.route }), 'the signing tool left at 1.2.0');
control(!agree({ hpp: texts.hpp, crypto: texts.crypto, route: texts.route.replace("RUNTIME_VERSION_STR = '1.3.0'", "RUNTIME_VERSION_STR = '1.2.0'") }), 'the Market server left at 1.2.0');
control(!agree({ hpp: texts.hpp, crypto: texts.crypto, route: texts.route.replace('RUNTIME_VERSION_CODE = 10300', 'RUNTIME_VERSION_CODE = 10200') }), 'the Market server code left at 10200');
control(!agree({ hpp: texts.hpp.replace('kRuntimeVersionStr = "1.3.0"', 'kRuntimeVersionStr = "1.2.0"'), crypto: texts.crypto, route: texts.route }), 'the core text left at 1.2.0');
control(!agree({ hpp: texts.hpp.replace('#define EMBER_POCKET_VERSION_MINOR 3', '#define EMBER_POCKET_VERSION_MINOR 2'), crypto: texts.crypto, route: texts.route }), 'the core numbers left at 1.2');
console.log('runtime_version_test: ' + (fails ? 'FAIL' : 'PASS') + ' (' + checks + ' checks, ' + fails + ' failed)');
process.exit(fails ? 1 : 0);

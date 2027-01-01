// node const_test.mjs: window/web/ember_window_const.mjs says the same numbers as window/core/ember_window.hpp, and the two type files
// name what the constants file has. Controls: a changed number in a copy of the text must be found.
import fs from 'node:fs';
import * as C from '../../web/ember_window_const.mjs';

const here = (f) => fs.readFileSync(new URL(f, import.meta.url), 'utf8');
const header = here('../../core/ember_window.hpp');
function differences(h) {
  const out = [], want = (name, a, b) => { if (JSON.stringify(a) !== JSON.stringify(b)) out.push(name + ': ' + JSON.stringify(a) + ' in the header, ' + JSON.stringify(b) + ' in JavaScript'); };
  const one = (re, what) => { const m = re.exec(h); if (!m) { out.push('not found in the header: ' + what); return NaN; } return Number(m[1]); };
  const list = (re) => Object.fromEntries([...h.matchAll(re)].map((m) => [m[1], Number(m[2])]));
  want('keys', Object.fromEntries([...h.matchAll(/X\((\d+), "KEY_\w+", "(\w+)"\)/g)].map((m) => [m[2], +m[1]]).sort()), Object.fromEntries(Object.entries(C.KEYS).sort()));
  const reasons = list(/\bEW_R_(\w+) = (\d+)/g); want('reasons', { OK: 0, ...reasons }, { ...C.REASON });
  const status = list(/\bEW_(RUNNING|FINISHED|TRAPPED|NOT_STARTED|STEP_LIMIT|LOG_LIMIT|WORK_LIMIT|RUN_IS_OVER|BAD_INPUT) = (-?\d+)/g); want('statuses', status, { ...C.STATUS });
  want('draw operations', list(/\bEW_D_(\w+) = (\d+)/g), { ...C.DRAW });
  want('start flags', list(/\bEW_(RECORD|SOUND|ANY_ENGINE) = (\d+)/g), { ...C.FLAG });
  const buttons = list(/\bEW_(LEFT|RIGHT|MIDDLE|BACK|FORWARD) = (\d+)/g); want('buttons', Object.fromEntries(Object.entries(buttons).map(([k, v]) => [k, 1 << v])), { ...C.BUTTON_MASK });
  want('input flags', list(/\bEW_(MOUSE_IN|FOCUSED) = (\d+)/g), { ...C.INPUT_FLAG });
  for (const which of ['Default', 'Least', 'Most']) { const list = C[which.toUpperCase() + '_LIMITS']; want(which + ' limits', new RegExp('k' + which + 'Limits\\s*= \\{([^}]*)\\}').exec(h)[1].split(',').map(Number), C.LIMIT_NAMES.map((n) => list[n])); want(which + ' limits, names', Object.keys(list), C.LIMIT_NAMES); }
  want('size of the limits', one(/sizeof\(EwLimits\) == (\d+)/, 'size of EwLimits'), C.LIMIT_BYTES);
  want('mark of the hash', /EW_ENGINE_MARK "([^"]*)"/.exec(h)[1], C.ENGINE_MARK);
  want('image kinds', /kind \((0 none, 1 pixels, 2 a picture)/.exec(h)?.[1], '0 none, 1 pixels, 2 a picture'); want('image kinds', [0, 1, 2], Object.values(C.SPRITE_KIND));
  want('version', one(/kAbiVersion = (\d+)/, 'kAbiVersion'), C.ABI_VERSION);
  want('log head', one(/kLogHead = (\d+)/, 'kLogHead'), C.LOG.HEAD);
  want('log places', Object.values(list(/\bEW_L_(STEPS|BODY|SEED|WORK_STEP|WORK_ENTRY|DEPTH|ENGINE|SOURCE|PARAMS) = (\d+)/g)), [C.LOG.AT_STEPS, C.LOG.AT_BODY, C.LOG.AT_SEED, C.LOG.AT_WORK_STEP, C.LOG.AT_WORK_ENTRY, C.LOG.AT_DEPTH, C.LOG.AT_ENGINE, C.LOG.AT_SOURCE, C.LOG.AT_PARAMS]);
  want('log version, params', [one(/kLogVersion = (\d+)/, 'kLogVersion'), one(/kMaxParams = (\d+)/, 'kMaxParams'), one(/kLogParamBytes = (\d+)/, 'kLogParamBytes')], [C.LOG.VERSION, C.MOST_PARAMS, C.PARAM_BYTES]);
  return out;
}
let fails = 0;
const say = (ok, text) => { if (!ok) fails++; console.log((ok ? 'ok   ' : 'FAIL ') + text); };
const d = differences(header); say(d.length === 0, 'the header and the JavaScript constants agree' + (d.length ? ': ' + d.join('; ') : ''));
for (const [what, from, to] of [['a key', 'X(44, "KEY_SPACE"', 'X(43, "KEY_SPACE"'], ['a reason', 'EW_R_TRAP = 18', 'EW_R_TRAP = 17'], ['a draw operation', 'EW_D_TEXT = 8', 'EW_D_TEXT = 7'], ['a limit', '{36000,', '{36001,'], ['a button', 'EW_MIDDLE = 2', 'EW_MIDDLE = 1'], ['the most depth', '2000000000, 512,', '2000000000, 513,'], ['a status', 'EW_WORK_LIMIT = 6', 'EW_WORK_LIMIT = 7'], ['the most params', 'kMaxParams = 4096', 'kMaxParams = 4095']]) {
  if (!header.includes(from)) throw new Error('control: ' + from);
  say(differences(header.replace(from, to)).length === 1, 'control: ' + what + ' changed in the header is found');
}
const types = here('../../web/ember_window.d.ts');
for (const n of ['KEYS', 'BUTTON_MASK', 'STATUS', 'REASON', 'DEFAULT_LIMITS', 'LEAST_LIMITS', 'MOST_LIMITS']) say(types.includes('export declare const ' + n + ':'), 'the types name ' + n);
const optional = [...(/interface Limits \{([\s\S]*?)\n\}/.exec(types) || ['', ''])[1].matchAll(/^  (\w+)\?: number;/gm)].map((m) => m[1]);
say(optional.join() === C.LIMIT_NAMES.join(), 'the types name the limits in the same order: ' + optional.join());
process.exit(fails ? 1 : 0);

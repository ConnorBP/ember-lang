// gen_sets.cjs <music_kit.js> <N> [out.txt]: the JavaScript generator's answers for the random sets of hb_gen.cpp.
// The random stream is xorshift32, which is exact in JavaScript and in C++ (an earlier probe used a multiply that passes 2^53).
// Three families of N cases: A generate, B retarget with locks, C reroll. One line each; the FNV-1a 64 of all lines is
// printed (and compared by hb_gen with the committed gen_sets.hash).
const fs = require('fs'), vm = require('vm');
const src = fs.readFileSync(process.argv[2], 'utf8');
const w = { EP: {} };
vm.runInNewContext(src, { window: w, Math, RangeError, Error, isFinite });
const M = w.EP.Music;
const N = +process.argv[3];
let x = 12345;
const r = n => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return (x >>> 8) % n; };
const BARS = [1, 2, 4, 8];
const draw = () => {
  const p = { mood: r(4), mode: r(8), bars: BARS[r(4)], seed: r(1000000), rolls: [r(1000), r(1000), r(1000), r(1000), r(1000)], drums: !!r(2), arp: !!r(2), tps: 5 + r(12), key: 0 };
  return p;
};
const fmt = (tag, t) => tag + ' ' + [t.lead, t.bass, t.arp, t.drums, t.chords].join(' ');
const out = [];
for (let i = 0; i < N; i++) { const p = draw(); out.push(fmt('A', M.generate(p))); }
for (let i = 0; i < N; i++) {
  const p0 = draw(); const t0 = M.generate(p0);
  const mood2 = r(4), seed2 = r(1000000), rolls2 = [r(1000), r(1000), r(1000), r(1000), r(1000)], lk = r(32);
  const t = M.retargetTune(t0, { mood: mood2, seed: seed2, rolls: rolls2, lock: { lead: !!(lk & 1), bass: !!(lk & 2), arp: !!(lk & 4), drums: !!(lk & 8), chords: !!(lk & 16) } });
  out.push(fmt('B' + lk, t));
}
for (let i = 0; i < N; i++) {
  const p0 = draw(); const t0 = M.generate(p0); const lane = r(5);
  out.push(fmt('C' + lane, M.reroll(t0, lane)));
}
const text = out.join('\n') + '\n';
if (process.argv[4]) fs.writeFileSync(process.argv[4], text);
let h = 14695981039346656037n;
for (const ch of Buffer.from(text)) { h ^= BigInt(ch); h = (h * 1099511628211n) & 0xFFFFFFFFFFFFFFFFn; }
console.log(h.toString(16).padStart(16, '0'));

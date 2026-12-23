'use strict';
const all = []; for (const f of ['./lv1.js', './lv2.js', './lv3.js', './lv4.js', './lv5.js']) { try { all.push(...require(f)); } catch (e) { if (e.code !== 'MODULE_NOT_FOUND') throw e; } }
all.forEach((l, i) => { l.n = i + 1; l.gatesUsed = l.gatesUsed || []; }); module.exports = all;

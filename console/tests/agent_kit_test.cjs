#!/usr/bin/env node
// agent_kit_test.cjs [REPO]: the agent kit (web/console/agent/ember-kit.mjs and what goes with it), against a real staged copy of the site served on
// 127.0.0.1 (a free port) by a small server of this test, which can also behave badly: answer the start page for a file that is not there (as the live
// site does), damage a download, lie in the manifest, go away. Every command is run as a person's agent would run it (a child process, its own cache and
// project folder). Then the whole MCP conversation as a client holds it.
//
// Each guard has a CONTROL: a copy of the kit with that guard cut out ("mutant") runs the same scenario, and the scenario must then FAIL, so that the
// check is shown to look at the guard. Needs node 18+, bash, python3 (the staging). Nothing here touches the network beyond 127.0.0.1. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');
const { spawn, execFileSync } = require('child_process');
const { pathToFileURL } = require('url');
const { REPO, KIT, KIT_TEXT, SITE_DIR, START_PAGE, scratch, check, finish, sha, fresh, write, serve, run, mcpSession, mutant, pngInfo, httpRaw, liveStart, makeReportBody, FAULT_BTN, LIVE_COUNTER,
  LAMP, BAD, FAULT, OVER, MULTI_MAIN, MULTI_UTIL, MULTI_UTIL_OK, SHADER, VOXEL, DEAD, FROZEN, SAVER } = require('./agent_kit_lib.cjs');

(async () => {
  // KIT_TEST_PART=K/N runs the K-th of N slices of the sections that stand alone (the short queue cuts a job off after five minutes); the others are skipped
  let secCount = 0;
  const secTotal = (require('fs').readFileSync(__filename, 'utf8').match(/^  if \(sec\(/gm) || []).length;
  const [partK, partN] = (process.env.KIT_TEST_PART || '').split('/').map(Number);
  const only = process.env.KIT_TEST_ONLY || '';   // KIT_TEST_ONLY=words runs just the sections whose title holds them
  const sec = (name) => { const i = secCount++; const on = only ? name.includes(only) : (!partN || Math.floor(i * partN / secTotal) === partK - 1); if (on) console.log(name); return on; };
  const kitMod = await import(pathToFileURL(KIT).href);
  const live = await serve(SITE_DIR);
  const SITE = live.url;
  const cache = fresh('cache');
  const baseOpts = (cwd) => ({ cwd, cache, site: SITE });

  // ============================ the staged site: manifest, skills, page ============================
  console.log('-- the staged site');
  const manifest = JSON.parse(fs.readFileSync(path.join(SITE_DIR, 'agent', 'manifest.json'), 'utf8'));
  check(manifest.format === 'ember-agent-kit' && Object.keys(manifest.files).length >= 10, 'the manifest lists ' + Object.keys(manifest.files).length + ' files');
  const wrong = Object.entries(manifest.files).filter(([rel, f]) => { try { const b = fs.readFileSync(path.join(SITE_DIR, rel)); return b.length !== f.bytes || sha(b) !== f.sha256; } catch (e) { return true; } });
  check(wrong.length === 0, 'every manifest entry matches its staged file by length and SHA-256 (' + wrong.map((w) => w[0]).join(', ') + ' do not)');
  check(['agent/ember-kit.mjs', 'ember_console.js', 'ember_console_js.js', 'cart_bundle.js', 'cart_share.js', 'ide_docs_data.js', 'editor.js', 'agent/skills/ember-game-maker/SKILL.md', 'agent/skills/ember-console/SKILL.md', 'agent/skills/ember-language/SKILL.md'].every((k) => manifest.files[k]),
    'the manifest has the kit, both engines, the page code the kit runs and all three skills');
  check(sha(fs.readFileSync(KIT)) === manifest.files['agent/ember-kit.mjs'].sha256, 'the kit the site serves is the kit of the repository');
  const sw = fs.readFileSync(path.join(SITE_DIR, 'sw.js'), 'utf8');
  check(fs.existsSync(path.join(SITE_DIR, 'agent', 'index.html')) && !/agent\//.test(sw), 'the offline store (sw.js) holds none of the kit files, though they are staged');
  check(!/agent\//.test(START_PAGE.toString().replace(/<a class="(?:top-agent|tb-btn menu-i)" href="agent\/" target="_blank" rel="noopener">[^<]*<\/a>/g, '')), 'the start page mentions the kit only in two links, at the top and in the menu (no script, no style)');
  check((START_PAGE.toString().match(/<a class="(?:top-agent|tb-btn menu-i)" href="agent\/" target="_blank" rel="noopener">Make games with your own AI agent<\/a>/g) || []).length === 2, 'the start page links to the agent page, in a tab of its own');
  const agentPage = fs.readFileSync(path.join(SITE_DIR, 'agent', 'index.html'), 'utf8');
  check(!/[^\x09\x0a\x20-\x7e]/.test(agentPage) && !/[^\x09\x0a\x20-\x7e]/.test(KIT_TEXT) && !/[^\x09\x0a\x20-\x7e]/.test(fs.readFileSync(path.join(REPO, 'ai-skills', 'ember-game-maker', 'SKILL.md'), 'utf8')), 'the page, the kit and the new skill are ASCII only');
  {
    // the way to share is publish; the long link with the game inside comes after, as a draft (the owner's order, kept by this check)
    const SKILL_MK = fs.readFileSync(path.join(REPO, 'ai-skills', 'ember-game-maker', 'SKILL.md'), 'utf8');
    const LLMS = fs.readFileSync(path.join(REPO, 'web', 'console', 'llms.txt'), 'utf8');
    const order = (t, first, later) => { const a = t.indexOf(first), b = t.indexOf(later); return a >= 0 && b >= 0 && a < b; };
    const pageOk = (t) => order(t, 'publishes it', '#share=') && order(t, 'publishes it', 'long link') && /<li>Make me a small game about a lighthouse and publish it\.<\/li>/.test(t) && !/<li>[^<]*\b(?:give me the link|and the link|a link)\b[^<]*<\/li>/i.test(t) && /<h2>Try it before you publish<\/h2>/.test(t) && order(t, 'How publishing works', 'Try it before you publish') && !/Nothing is published by that link: it carries/.test(t);
    check(pageOk(agentPage), 'the page leads with publishing: it names "publishes it" before any link with the game inside, the example sentence asks to publish, no example asks for a link only, and "Try it before you publish" stands further down');
    check(!pageOk(agentPage.replace('Make me a small game about a lighthouse and publish it.', 'Make me a small game about a lighthouse, test it, and give me the link.')) && !pageOk(agentPage.replace('<h2>Try it before you publish</h2>', '<h2>Try it</h2>')) && !pageOk(agentPage.replace('publishes it', 'makes it').replace('publish it', 'make it')), 'control: the page with a link-only example, without the draft section, or without the word publish is not accepted');
    const skillOk = (t) => /^10\. \*\*Publish it, and give the short link/m.test(t) && !/Give the person the link/.test(t) && order(t, '10. **Publish it', '## Try it before you publish') && !/nothing is published by it\.\s*$/m.test(t.split('\n').filter((l) => /^10\./.test(l)).join('\n')) && /the person's yes in the browser IS the question/.test(t) && /\(`\?cart=NAME`\)/.test(t);
    check(skillOk(SKILL_MK), 'the game-maker skill: step 10 is publish and the short link, the person\'s yes is the question, and the long link is "Try it before you publish" further down');
    check(!skillOk(SKILL_MK.replace('10. **Publish it, and give the short link', '10. **Give the person the link')) && !skillOk(SKILL_MK.replace('## Try it before you publish', '## A draft')), 'control: the skill with the old step 10, or without the draft section, is not accepted');
    const llmsOk = (t) => order(t, 'publish games', 'link (a long draft link') && /publish and give the short link/.test(t) && !/\bshare games\b/.test(t);
    check(llmsOk(LLMS) && !llmsOk(LLMS.replace('publish games', 'share games')), 'llms.txt: agents make, play, test and PUBLISH games; link is named as a draft link (control: the old words are not accepted)');
    const helpTxt = (await run(KIT, ['help'], baseOpts(fresh('helpmk')))).out;
    check(/a long DRAFT address, for trying a game before publishing[^\n]*to share, publish/.test(helpTxt), 'help: link is a draft address and says that publish is the way to share');
    const lk = fresh('linkfirst');
    await run(KIT, ['init'], baseOpts(lk));
    const lr = await run(KIT, ['link', 'game'], baseOpts(lk));
    check(lr.code === 0 && /^link: this is a draft link, for trying the game before you publish it; to share it, publish it/.test(lr.out), 'link: its first line says it is a draft and names publish as the way to share');
    const agents = fs.readFileSync(path.join(lk, 'AGENTS.md'), 'utf8');
    check(order(agents, 'publish game --title', 'a long draft link') && /a long draft link, for trying the game before it is published/.test(agents) && /publish it \(ONE game\)/.test(agents), 'AGENTS.md (written by init): publish is the end of the work and link is a draft');
  }
  const refs = [...agentPage.matchAll(/(?:src|href)="([^"#]+)["#]/g)].map((m) => m[1]).filter((r) => !/^https?:/.test(r));
  const missingRefs = refs.filter((r) => !fs.existsSync(path.join(SITE_DIR, 'agent', r.replace(/\?.*$/, ''))) && !fs.existsSync(path.join(SITE_DIR, 'agent', r, 'index.html')));
  check(refs.length >= 4 && missingRefs.length === 0, 'the agent page refers only to files of the site (' + refs.length + ' references; missing: ' + missingRefs.join(', ') + ')');
  check(!/<script src=|https?:\/\/(?!ember\.segfault\.site|nodejs\.org|github\.com)/.test(agentPage), 'the agent page loads no outside script or style, and links only to nodejs.org and the repository besides the site');
  check(/ember-kit\.mjs -o ember-kit\.mjs &amp;&amp; node ember-kit\.mjs init/.test(agentPage), 'the agent page shows the one command (curl, then init)');
  const llms = fs.readFileSync(path.join(SITE_DIR, 'llms.txt'), 'utf8');
  check(/^# Ember Pocket/.test(llms) && /^> /m.test(llms) && !/<html/i.test(llms), 'llms.txt is real text (a title and a summary), not the start page');
  const llmsLinks = [...llms.matchAll(/\]\(https:\/\/ember\.segfault\.site\/([^)]*)\)/g)].map((m) => m[1]);
  const llmsMissing = llmsLinks.filter((r) => r && !fs.existsSync(path.join(SITE_DIR, r)) && !fs.existsSync(path.join(SITE_DIR, r, 'index.html')));
  check(llmsLinks.length >= 5 && llmsMissing.length === 0, 'every address in llms.txt is a staged file (' + llmsLinks.length + '; missing: ' + llmsMissing.join(', ') + ')');

  console.log('-- the skills, the plugin and the marketplace');
  for (const name of ['ember-game-maker', 'ember-console', 'ember-language']) {
    const t = fs.readFileSync(path.join(REPO, 'ai-skills', name, 'SKILL.md'), 'utf8');
    const fm = /^---\nname: ([a-z0-9-]+)\ndescription: ([^\n]+)\n---\n/.exec(t);
    check(!!fm && fm[1] === name && fm[2].length <= 1536 && t.split('\n').length < 500 + (name === 'ember-game-maker' ? 0 : 5000), name + ': frontmatter name and description (' + (fm ? fm[2].length : 0) + ' of 1,536 characters)');
  }
  const maker = fs.readFileSync(path.join(REPO, 'ai-skills', 'ember-game-maker', 'SKILL.md'), 'utf8');
  check(maker.split('\n').length < 500 && /^description: [^\n]{0,200}(make|Use)/i.test(maker.split('\n')[2]), 'ember-game-maker is under 500 lines (' + maker.split('\n').length + ') and its description starts with what it is for');
  try { execFileSync('python3', [path.join(REPO, 'tools', 'agent_kit', 'sync_plugin.py'), '--check', REPO], { stdio: 'pipe' }); check(true, 'plugins/ember-pocket holds current copies of the kit and the skills (sync_plugin.py --check)'); }
  catch (e) { check(false, 'plugins/ember-pocket is out of step: ' + (e.stdout || '').toString().slice(0, 200)); }
  const mk = JSON.parse(fs.readFileSync(path.join(REPO, '.claude-plugin', 'marketplace.json'), 'utf8'));
  const pj = JSON.parse(fs.readFileSync(path.join(REPO, 'plugins', 'ember-pocket', '.claude-plugin', 'plugin.json'), 'utf8'));
  const pm = JSON.parse(fs.readFileSync(path.join(REPO, 'plugins', 'ember-pocket', '.mcp.json'), 'utf8'));
  check(mk.name === 'ember-lang' && mk.owner && mk.owner.name && mk.plugins.length === 1 && mk.plugins[0].name === 'ember-pocket' && mk.plugins[0].source === './plugins/ember-pocket' && fs.existsSync(path.join(REPO, 'plugins', 'ember-pocket')), 'the marketplace file names the plugin and its folder');
  check(pj.name === 'ember-pocket' && /^[a-z0-9-]+$/.test(pj.name) && pm.mcpServers.ember.command === 'node' && pm.mcpServers.ember.args[0] === '${CLAUDE_PLUGIN_ROOT}/ember-kit.mjs' && pm.mcpServers.ember.args[1] === 'mcp', 'the plugin manifest and its MCP server (${CLAUDE_PLUGIN_ROOT}/ember-kit.mjs mcp)');
  check(!/\/home\/|C:\\Users|Co-Authored|Generated with/.test(JSON.stringify([mk, pj, pm]) + KIT_TEXT + maker + llms + agentPage), 'no local path or attribution line in what is published');

  // ============================ units of the kit's own code ============================
  console.log('-- keys, pictures, values (the kit as a library)');
  const K = kitMod;
  // the button numbers are the ones the page uses for its keys: read them out of app.js (found by trial 2: the first table was wrong)
  {
    const app = fs.readFileSync(path.join(REPO, 'web', 'console', 'app.js'), 'utf8');
    const km = /KeyZ: 4[^}]*}/.exec(app) && /const KEYMAP = \{([^}]*)\}/.exec(app)[1];
    const bit = (code) => Number(new RegExp(code + ': (\\d+)').exec(km)[1]);
    const want = { left: bit('ArrowLeft'), right: bit('ArrowRight'), up: bit('ArrowUp'), down: bit('ArrowDown'), a: bit('KeyZ'), b: bit('KeyX'), start: bit('Enter'), select: bit('ShiftLeft'), x: bit('KeyC'), y: bit('KeyV'), l: bit('KeyQ'), r: bit('KeyE') };
    const bad = Object.entries(want).filter(([n, b]) => K.BUTTON_BITS[n] !== b);
    check(bad.length === 0, 'buttons: the kit numbers every button as the page does (' + bad.map((b) => b[0]).join(', ') + ' differ)');
    const guide = fs.readFileSync(path.join(REPO, 'docs', 'guide', '40-console', '00-ember-pocket.md'), 'utf8');
    check(/\| LEFT \| RIGHT \| UP \| DOWN \| A \| B \| START \| SELECT \|/.test(guide), 'buttons: the guide still lists them in the same order (0 left, 1 right, 2 up, 3 down, 4 a, 5 b, 6 start, 7 select)');
    for (const f of ['ember-game-maker', 'ember-console']) {
      const t = fs.readFileSync(path.join(REPO, 'ai-skills', f, 'SKILL.md'), 'utf8');
      check(!/btn\(2\)[^\n]*(Left|px -= 2)/.test(t) && !/0 up 1 down/.test(t), 'buttons: the ' + f + ' skill does not say left is 2');
    }
    const mm = mutant('buttons', 'export const BUTTON_BITS = { left: 0, right: 1, up: 2, down: 3,', 'export const BUTTON_BITS = { up: 0, down: 1, left: 2, right: 3,');
    const MK = await import(pathToFileURL(mm).href + '?m=1');
    check(Object.entries(want).some(([n, b]) => MK.BUTTON_BITS[n] !== b), 'control: the old (wrong) numbering is noticed by the comparison above');
  }
  const segs = K.parseKeys('right 30, right+a 4, wait 20, (left 5, a 2) x3');
  const frames = K.keyFrames(segs);
  check(frames.length === 30 + 4 + 20 + 3 * 7 && frames[0].mask === 2 && frames[30].mask === (2 | 16) && frames[34].mask === 0 && frames[54].mask === 1, 'keys: holds, combinations, waits and repeated groups come out tick by tick (' + frames.length + ' ticks)');
  check(K.keysToText(frames) === 'right 30, right+a 4, wait 20, left 5, a 2, left 5, a 2, left 5, a 2', 'keys: a frame list becomes the same script again');
  check(K.keyFrames(K.parseKeys('ls=-100/50+a 2'))[0].axes[0] === -100 && K.keyFrames(K.parseKeys('ls=-100/50+a 2'))[0].mask === 16, 'keys: a stick position with a button');
  for (const bad of ['jump 3', 'right+fly 3', '(left 5', 'x 3 4', 'right 99999999', '((((((((((a))))))))))']) {
    let msg = '';
    try { K.parseKeys(bad); } catch (e) { msg = e.message; }
    check(/Cannot read the keys/.test(msg), 'keys: "' + bad + '" is refused with an example (' + msg.slice(0, 60) + ')');
  }
  check(K.parseKeys('').length === 0 && K.parseKeys('  ,  ').length === 0, 'keys: nothing is nothing');
  const lit = K.litFrame(new Uint8Array(160 * 144).fill(7), Uint8Array.from({ length: 64 }, (_, i) => (i % 4 === 3 ? 255 : 200)), null, 50, 160, 144, 1);
  const lit2 = K.litFrame(new Uint8Array(160 * 144).fill(7), Uint8Array.from({ length: 64 }, (_, i) => (i % 4 === 3 ? 255 : 200)), new Uint8Array(160 * 144).fill(25), 100, 160, 144, 1);
  check(lit[0] === 100 && lit2[0] === 50 && lit2[1] === 50, 'light: backlight 50 halves a colour, and the light plane (25 here) wins over the backlight where it is on');
  const img = K.pngEncode(new Uint8Array(30 * 20 * 3).fill(9), 30, 20);
  const info = pngInfo(img);
  check(info && info.w === 30 && info.h === 20, 'a PNG the kit writes decodes: size, chunk checks, pixel data');
  const sheet = K.contactSheet([{ tick: 0, rgb: new Uint8Array(30 * 20 * 3), w: 30, h: 20 }, { tick: 120, rgb: new Uint8Array(30 * 20 * 3).fill(200), w: 30, h: 20 }], 4);
  check(sheet.w === 2 * (90 + 6) + 6 && sheet.h === 60 + 21 + 2 * 6, 'a contact sheet leaves room for the tick under each picture (' + sheet.w + ' x ' + sheet.h + ')');
  const pw = K.parseWatch;
  check(pw('42') === 42 && pw('-7') === -7 && pw('1') === 1 && pw('0.25') === 0.25 && pw('none') === null && typeof pw('123456789012345678') === 'bigint', 'values: numbers, floats, none and numbers beyond 2^53');
  check(JSON.stringify(pw('4[0,11,0,-33]')) === '{"len":4,"items":[0,11,0,-33],"more":false}' && pw('11[0,10,20,30,40,50,60,70..]').more === true && pw('11[0,10,20,30,40,50,60,70..]').items.length === 8 && pw('2{7:70,9:90}').entries[9] === 90 && pw('1{"Romi":7}').entries.Romi === 7, 'values: lists (also cut after 8) and maps');
  const r1 = K.rng(5), r2 = K.rng(5), r3 = K.rng(6);
  const a1 = [r1(), r1(), r1()], a2 = [r2(), r2(), r2()], a3 = [r3(), r3(), r3()];
  check(a1.join() === a2.join() && a1.join() !== a3.join(), 'soak: the same seed gives the same players, another seed another');
  check(K.keysToText(K.randomPlayer(3, 200)) === K.keysToText(K.randomPlayer(3, 200)) && K.randomPlayer(3, 200).length === 200, 'soak: a random player is repeatable and as long as asked');
  let ee = '';
  try { K.expect(3).toBe(4); } catch (e) { ee = e.message; }
  check(ee === 'expected 3 to be 4', 'expect: a wrong value says what it saw and what it wanted');
  check((() => { try { K.expect(3).not.toBe(3); return false; } catch (e) { return true; } })() && (() => { K.expect([1, 2]).toContain(2); K.expect('abc').toContain('b'); K.expect(5).toBeGreaterThan(4); K.expect({ a: 1 }).toEqual({ a: 1 }); return true; })(), 'expect: not, toContain, toBeGreaterThan, toEqual');

  // ============================ the path guard (the MCP server and --root) ============================
  console.log('-- the path guard');
  async function guardScenario(kit) {
    const base = fresh('guard');
    const proj = path.join(base, 'proj'), outside = path.join(base, 'outside');
    write(path.join(proj, 'game', 'main.ember'), LAMP);
    write(path.join(outside, 'secret.ember'), LAMP.replace('Lamp Catcher', 'SECRET'));
    fs.symlinkSync(outside, path.join(proj, 'link'));
    const s = mcpSession(kit, { cwd: proj, cache, site: SITE });
    await s.call({ jsonrpc: '2.0', id: 1, method: 'initialize', params: { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 't', version: '1' } } });
    const res = {};
    let id = 10;
    for (const [k, p] of [['inside', 'game/main.ember'], ['dotdot', '../outside/secret.ember'], ['absolute', path.join(outside, 'secret.ember')], ['symlink', 'link/secret.ember'], ['dotdot2', 'game/../../outside/secret.ember']]) {
      const r = await s.call({ jsonrpc: '2.0', id: ++id, method: 'tools/call', params: { name: 'ember_check', arguments: { path: p } } });
      res[k] = r.result;
    }
    // writing: a picture to a path outside through the sheet is not offered by the tools; the output folder is inside
    const w = await s.call({ jsonrpc: '2.0', id: ++id, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game/main.ember', keys: 'right 3', shots: 'last' } } });
    await s.end();
    return {
      inside: res.inside && !res.inside.isError && /ok/.test(res.inside.content[0].text),
      refusedDotDot: res.dotdot.isError && /\.\.|outside/.test(res.dotdot.content[0].text) && !/SECRET/.test(JSON.stringify(res.dotdot)),
      refusedAbsolute: res.absolute.isError && /outside the project folder/.test(res.absolute.content[0].text),
      refusedLink: res.symlink.isError && /outside the project folder/.test(res.symlink.content[0].text),
      refusedDotDot2: res.dotdot2.isError,
      wroteInside: !w.result.isError && fs.existsSync(path.join(proj, '.ember-kit', 'out', 'shot-000003.png')) && !fs.existsSync(path.join(base, '.ember-kit')),
    };
  }
  const g = await guardScenario(KIT);
  check(g.inside, 'guard: a path inside the project works (the control that the others refuse for the right reason)');
  check(g.refusedDotDot && g.refusedDotDot2, 'guard: ".." is refused, also in the middle of a path, and the file outside is not read');
  check(g.refusedAbsolute, 'guard: an absolute path outside the project folder is refused');
  check(g.refusedLink, 'guard: a symbolic link out of the project folder is refused (the real path is checked)');
  check(g.wroteInside, 'guard: pictures go below the project folder only');
  const m1 = await guardScenario(mutant('guard-all', 'if (!isInside(realRoot, real)) throw outside();', ''));
  const m1b = await guardScenario(mutant('guard-dots', "if (p.split(/[\\\\/]+/).includes('..')) return", 'if (false) return'));
  const m2 = await guardScenario(mutant('guard-real', 'try { solid = fs.realpathSync(probe); }', 'try { solid = probe; }'));
  check(!m1.refusedAbsolute && !m1.refusedLink, 'control: without the final check an absolute path and a link get through (the scenario notices)');
  check(m1b.refusedDotDot, 'control: without the ".." test alone the real-path check still refuses (two layers: the dots are caught a second way)');
  check(!m2.refusedLink, 'control: without resolving links a link out of the folder gets through (the scenario notices)');

  // --root on the command line, the same guard
  {
    const base = fresh('root');
    write(path.join(base, 'proj', 'game', 'main.ember'), LAMP);
    write(path.join(base, 'other', 'g.ember'), LAMP);
    const r = await run(KIT, ['check', '../other/g.ember', '--root', path.join(base, 'proj')], { ...baseOpts(path.join(base, 'proj')) });
    const ok = await run(KIT, ['check', 'game', '--root', path.join(base, 'proj')], { ...baseOpts(path.join(base, 'proj')) });
    check(r.code === 2 && /\.\./.test(r.err) && ok.code === 0, 'guard: --root DIR on the command line refuses a path outside it (exit 2) and takes one inside');
  }

  // ============================ init ============================
  console.log('-- init');
  const P = fresh('project');
  fs.copyFileSync(KIT, path.join(P, 'ember-kit.mjs'));
  const i1 = await run(path.join(P, 'ember-kit.mjs'), ['init'], baseOpts(P));
  check(i1.code === 0 && /written/.test(i1.out), 'init: exit 0 in an empty folder and says what it wrote');
  const expectFiles = ['game/main.ember', 'tests/first.test.mjs', '.mcp.json', '.agents/mcp_config.json', '.agents/plugins/ember-pocket/plugin.json', '.agents/plugins/ember-pocket/mcp_config.json', 'AGENTS.md', 'CLAUDE.md', '.ember-kit/.gitignore',
    '.claude/skills/ember-game-maker/SKILL.md', '.claude/skills/ember-console/SKILL.md', '.claude/skills/ember-language/SKILL.md', '.agents/skills/ember-game-maker/SKILL.md', '.agents/skills/ember-language/SKILL.md'];
  check(expectFiles.every((f) => fs.existsSync(path.join(P, f))), 'init: wrote the game, the test, the skills for both agents, the MCP settings for both, AGENTS.md and CLAUDE.md (missing: ' + expectFiles.filter((f) => !fs.existsSync(path.join(P, f))).join(', ') + ')');
  const mcpj = JSON.parse(fs.readFileSync(path.join(P, '.mcp.json'), 'utf8'));
  check(mcpj.mcpServers.ember.command === 'node' && mcpj.mcpServers.ember.args[0] === '${CLAUDE_PROJECT_DIR:-.}/ember-kit.mjs' && mcpj.mcpServers.ember.args[1] === 'mcp' && mcpj.mcpServers.ember.type === 'stdio', 'init: the Claude Code settings use ${CLAUDE_PROJECT_DIR:-.} and say stdio');
  const agj = JSON.parse(fs.readFileSync(path.join(P, '.agents', 'mcp_config.json'), 'utf8'));
  check(path.isAbsolute(agj.mcpServers.ember.args[0]) && agj.mcpServers.ember.args[0] === path.join(P, 'ember-kit.mjs'), 'init: the Antigravity settings carry an absolute path (it documents no variables)');
  check(fs.readFileSync(path.join(P, 'CLAUDE.md'), 'utf8').trim() === '@AGENTS.md', 'init: CLAUDE.md points to AGENTS.md');
  check(sha(fs.readFileSync(path.join(P, '.claude', 'skills', 'ember-game-maker', 'SKILL.md'))) === manifest.files['agent/skills/ember-game-maker/SKILL.md'].sha256, 'init: the skill written is the one the site serves');
  {
    const frag = (/href="\.\.\/(#share=[^"]+)"/.exec(agentPage) || [])[1] || '';
    const dec = require(path.join(SITE_DIR, 'cart_share.js')).decodeHash(frag);
    const written = fs.readdirSync(path.join(P, 'game')).filter((f) => /\.ember$/.test(f)).sort();
    check(dec.ok && JSON.stringify(Object.keys(dec.project.files).sort()) === JSON.stringify(written) && written.length >= 7 && written.every((f) => dec.project.files[f] === fs.readFileSync(path.join(P, 'game', f), 'utf8')), 'the page\'s "Play it here" is the very game init writes, every file of it (make the link again with "link game" when the starter game changes)');
    const oo = await run(path.join(P, 'ember-kit.mjs'), ['play', 'game', '--offline', '--ticks', '5'], baseOpts(P));
    const c2 = fresh('cache'), P2 = fresh('project');
    await run(KIT, ['init'], { cwd: P2, cache: c2, site: SITE });
    const mark = live.log.length;
    const off = [];
    for (const a of [['check', 'game'], ['play', 'game', '--ticks', '5'], ['test'], ['soak', 'game', '--runs', '1', '--ticks', '60'], ['docs', 'beep'], ['link', 'game']]) { const r = await run(path.join(P2, 'ember-kit.mjs'), [...a, '--offline'], { cwd: P2, cache: c2, site: SITE }); if (r.code !== 0) off.push(a[0] + ' ' + r.code + ' ' + r.err.slice(0, 90)); }
    check(oo.code === 0 && off.length === 0 && live.log.length === mark, 'after init everything works without a network: check, play, test, soak, docs, link (' + (off.join(' | ') || 'no request to the site') + ')');
  }
  const snapshot = () => Object.fromEntries(expectFiles.map((f) => [f, sha(fs.readFileSync(path.join(P, f)))]));
  const before = snapshot();
  const i2 = await run(path.join(P, 'ember-kit.mjs'), ['init'], baseOpts(P));
  check(i2.code === 0 && JSON.stringify(snapshot()) === JSON.stringify(before) && /kept/.test(i2.out) && /0 written/.test(i2.out), 'init twice: nothing is overwritten or duplicated, and it says what it kept');

  async function existingScenario(kit) {
    const d = fresh('existing');
    fs.copyFileSync(kit, path.join(d, 'ember-kit.mjs'));
    write(path.join(d, 'game', 'main.ember'), '// MINE\n' + LAMP);
    write(path.join(d, 'AGENTS.md'), 'my own rules\n');
    write(path.join(d, '.mcp.json'), JSON.stringify({ mcpServers: { other: { command: 'x', args: [] } }, theme: 'dark' }, null, 2));
    write(path.join(d, '.agents', 'mcp_config.json'), '{ "mcpServers": { broken json here ');
    write(path.join(d, '.claude', 'skills', 'ember-game-maker', 'SKILL.md'), 'my edited skill\n');
    const r = await run(path.join(d, 'ember-kit.mjs'), ['init'], baseOpts(d));
    const mj = JSON.parse(fs.readFileSync(path.join(d, '.mcp.json'), 'utf8'));
    return {
      code: r.code,
      gameKept: fs.readFileSync(path.join(d, 'game', 'main.ember'), 'utf8').startsWith('// MINE\n'),
      agentsKept: fs.readFileSync(path.join(d, 'AGENTS.md'), 'utf8') === 'my own rules\n',
      skillKept: fs.readFileSync(path.join(d, '.claude', 'skills', 'ember-game-maker', 'SKILL.md'), 'utf8') === 'my edited skill\n',
      merged: !!mj.mcpServers.other && !!mj.mcpServers.ember && mj.theme === 'dark',
      brokenKept: fs.readFileSync(path.join(d, '.agents', 'mcp_config.json'), 'utf8') === '{ "mcpServers": { broken json here ' && /not valid JSON/.test(r.out),
    };
  }
  const ex = await existingScenario(KIT);
  check(ex.code === 0 && ex.gameKept && ex.agentsKept && ex.skillKept, 'init over existing files: the game, AGENTS.md and an edited skill are left as they are');
  check(ex.merged, 'init over existing settings: .mcp.json keeps its other servers and other keys and gains "ember"');
  check(ex.brokenKept, 'init over broken JSON: the file is left alone byte for byte and the report says it is not valid JSON, with the entry to add');
  const exM1 = await existingScenario(mutant('init-overwrite', '    if (there) {', '    if (false) {'));
  const exM2 = await existingScenario(mutant('init-json', "catch { alone('it is not valid JSON'); return; }", 'catch { obj = {}; }'));
  check(!(exM1.gameKept && exM1.agentsKept && exM1.skillKept), 'control: a kit that overwrites changes the files (the scenario notices)');
  check(!exM2.brokenKept, 'control: a kit that treats broken JSON as empty destroys it (the scenario notices)');
  {
    // a site other than the official one is remembered by init: the next command in the folder needs no --site (found by the trial)
    const d = fresh('remember');
    fs.copyFileSync(KIT, path.join(d, 'ember-kit.mjs'));
    await run(path.join(d, 'ember-kit.mjs'), ['init', '--site', SITE], { cwd: d, cache, site: '' });
    const r = await run(path.join(d, 'ember-kit.mjs'), ['check', 'game'], { cwd: d, cache, site: '' });
    check(r.code === 0 && /ok/.test(r.out), 'init remembers the site it was given: "check" in that folder needs no --site');
    const mm = mutant('remember', 'if (env.site.base !== DEFAULT_SITE) writeSites((j) => { j.folders[dir] = env.site.base; });\n  else if', 'if');
    const d2 = fresh('remember2');
    fs.copyFileSync(mm, path.join(d2, 'ember-kit.mjs'));
    await run(path.join(d2, 'ember-kit.mjs'), ['init', '--site', SITE], { cwd: d2, cache, site: '' });
    const r2 = await run(path.join(d2, 'ember-kit.mjs'), ['check', 'game', '--offline'], { cwd: d2, cache: fresh('cache'), site: '' });
    check(r2.code !== 0, 'control: a kit that does not remember the site does not find it again (the scenario notices)');
  }
  const di = await run(path.join(P, 'ember-kit.mjs'), ['init', path.join(P, 'sub', 'deeper')], baseOpts(P));
  check(di.code === 0 && fs.existsSync(path.join(P, 'sub', 'deeper', 'game', 'main.ember')) && fs.existsSync(path.join(P, 'sub', 'deeper', 'ember-kit.mjs')), 'init DIR: makes the folder and brings the kit file along');

  // ============================ check, play, test, soak, docs, link, version ============================
  console.log('-- the commands, on the first game of init');
  const T0 = Date.now();
  const c0 = await run(KIT, ['check', 'game'], baseOpts(P));
  check(c0.code === 0 && /^check game\/main\.ember: ok/.test(c0.out), 'check: the first game compiles (exit 0)');
  const p0 = await run(KIT, ['play', 'game', '--keys', 'right 30, up 10, a 2, wait 10', '--shots', '0,20,52', '--seed', '5'], baseOpts(P));
  check(p0.code === 0 && /result: ok/.test(p0.out) && /cost: peak/.test(p0.out) && /sound: \d+ sounds?|sound: none/.test(p0.out) && /sheet: /.test(p0.out), 'play: runs the keys, says ok, the cost against the budget and where the sheet is');
  const sheetP = pngInfo(fs.readFileSync(path.join(P, '.ember-kit', 'out', 'sheet.png')));
  check(sheetP && sheetP.w === 3 * (480 + 6) + 6 && sheetP.colours >= 3, 'play: the contact sheet is a real PNG of the three pictures side by side with more than one colour in it (' + (sheetP && sheetP.w + 'x' + sheetP.h) + ')');
  check(fs.existsSync(path.join(P, '.ember-kit', 'out', 'shot-000020.png')) && pngInfo(fs.readFileSync(path.join(P, '.ember-kit', 'out', 'shot-000052.png'))).w === 480, 'play: single pictures are 480 x 432 (3 times the screen)');
  const w0 = await run(KIT, ['play', 'game', '--keys', 'right 10', '--watch', 'px,score', '--shots', '0,10'], baseOpts(P));
  check(/t0 px=80 score=0/.test(w0.out) && /t10 px=100 score=0/.test(w0.out), 'play --watch: reads globals at the shots (' + (w0.out.match(/t10 [^\n]*/) || [''])[0] + ')');
  const js0 = await run(KIT, ['check', 'game', '--json'], baseOpts(P));
  let jsOk = false;
  try { const j = JSON.parse(js0.out); jsOk = j.ok === true && j.code === 0 && typeof j.text === 'string'; } catch (e) { jsOk = false; }
  check(jsOk && js0.err === '', 'check --json: one JSON document on stdout, nothing on stderr');
  const t0 = await run(KIT, ['test'], baseOpts(P));
  check(t0.code === 0 && /4 tests passed/.test(t0.out), 'test: the four tests init wrote pass (' + (t0.out.split('\n')[0]) + ')');
  check(fs.existsSync(path.join(P, '.ember-kit', 'out', 'tests', 'a_spark_makes_the_flame_bigger_and_is_heard-bigger.png')), 'test: game.shot() writes a picture');
  const so0 = await run(KIT, ['soak', 'game', '--runs', '4', '--ticks', '600'], baseOpts(P));
  check(so0.code === 0 && /no faults/.test(so0.out), 'soak: four random players on the first game find nothing (exit 0)');
  const d0 = await run(KIT, ['docs', 'spr_fit'], baseOpts(P));
  check(d0.code === 0 && /spr_fit\(id: i64, x: i64, y: i64, w: i64, h: i64, flags: i64\)/.test(d0.out), 'docs: a native is found with its signature');
  const d1 = await run(KIT, ['docs', 'light', 'plane'], baseOpts(P));
  check(d1.code === 0 && /light/i.test(d1.out) && d1.out.length < 6000, 'docs: words from the guide find a few short hits');
  const d2 = await run(KIT, ['docs', 'qqzzxxnothing'], baseOpts(P));
  check(d2.code === 0 && /nothing found/.test(d2.out), 'docs: nothing found says so');
  const d3 = await run(KIT, ['docs', 'draw', 'a', 'sprite', 'qqzzxx'], baseOpts(P));
  check(d3.code === 0 && /none with every word/.test(d3.out) && /sprite/i.test(d3.out), 'docs: when no place has all the words, the places with most of them are given, and it says so');
  const l0 = await run(KIT, ['link', '--full', 'game'], baseOpts(P));
  const url = (l0.out.trim().split('\n').find((l) => l.startsWith('http')) || '');
  check(/This link opens on http:\/\/127\.0\.0\.1:\d+\/ /.test(l0.out), 'link: from a site that is not the public one, it says which site the link opens on');
  check(l0.code === 0 && url.startsWith(SITE + '#share=1.'), 'link: gives the address on the site it used (' + url.slice(0, 50) + '...)');
  {
    const Share = require(path.join(SITE_DIR, 'cart_share.js'));
    const dec = Share.decodeHash(url.slice(url.indexOf('#')));
    check(dec.ok && dec.project.files['main.ember'] === fs.readFileSync(path.join(P, 'game', 'main.ember'), 'utf8') && dec.project.title === 'Spark in the Rain', 'link: the page\'s own decoder opens it and finds the game and its title unchanged');
  }
  const v0 = await run(KIT, ['version'], baseOpts(P));
  check(v0.code === 0 && /ember-kit \d+\.\d+\.\d+/.test(v0.out) && /can read game values/.test(v0.out) && /WebAssembly build/.test(v0.out), 'version: kit, site, engine and whether it can read values');
  const h0 = await run(KIT, ['help'], baseOpts(P));
  const u0 = await run(KIT, ['frobnicate'], baseOpts(P));
  const u1 = await run(KIT, ['play'], baseOpts(fresh('nogame')));
  const u2 = await run(KIT, ['play', 'game', '--bogus', '1'], baseOpts(P));
  const u3 = await run(KIT, ['play', 'nosuchfile.ember'], baseOpts(P));
  check(h0.code === 0 && /node ember-kit\.mjs check/.test(h0.out) && u0.code === 2 && u1.code === 2 && u2.code === 2 && u3.code === 2, 'wrong use: help is exit 0; an unknown command, a missing game, an unknown option and a missing file are exit 2 with a plain message');
  console.log('   (the commands above took ' + ((Date.now() - T0) / 1000).toFixed(1) + ' s)');

  // ============================ games that go wrong ============================
  console.log('-- a game with a compile error, one that faults, one over budget, several files, a shader, a block world');
  const G = fresh('games');
  write(path.join(G, 'bad.ember'), BAD);
  write(path.join(G, 'fault.ember'), FAULT);
  write(path.join(G, 'over.ember'), OVER);
  write(path.join(G, 'multi', 'main.ember'), MULTI_MAIN);
  write(path.join(G, 'multi', 'util.ember'), MULTI_UTIL);
  write(path.join(G, 'shader.ember'), SHADER);
  write(path.join(G, 'voxel.ember'), VOXEL);
  write(path.join(G, 'lamp.ember'), LAMP);
  const cb = await run(KIT, ['check', 'bad.ember'], baseOpts(G));
  check(cb.code === 1 && /^bad\.ember:4:5: unknown function 'rectt'/m.test(cb.out) && /did you mean 'rect'/.test(cb.out), 'compile error: exit 1, file:line:col and the message, which says what was meant (' + (cb.out.split('\n')[1] || '') + ')');
  const pb = await run(KIT, ['play', 'bad.ember'], baseOpts(G));
  check(pb.code === 1 && /does not compile/.test(pb.out), 'play of a game that does not compile: exit 1 and the problem, no picture');
  const pf = await run(KIT, ['play', 'fault.ember', '--ticks', '20'], baseOpts(G));
  check(pf.code === 1 && /FAULT at tick 4: .*index out of range\s+at fault\.ember:7/.test(pf.out) && /play fault\.ember: 4 ticks/.test(pf.out), 'fault: exit 1, the tick, the message and file:line (' + (pf.out.match(/FAULT[^\n]*/) || [''])[0] + ')');
  check(fs.existsSync(path.join(G, '.ember-kit', 'out', 'shot-000004.png')), 'fault: the picture at the fault is kept');
  const po = await run(KIT, ['play', 'over.ember', '--ticks', '10'], baseOpts(G));
  check(po.code === 1 && /FAULT at tick 3: .*budget exceeded/.test(po.out) && /cost: peak 100%/.test(po.out), 'over budget: exit 1, "budget exceeded" and the peak at 100%');
  const cm = await run(KIT, ['check', 'multi'], baseOpts(G));
  check(cm.code === 1 && /^multi\/util\.ember:4:5: unknown function 'nosuch'/m.test(cm.out), 'several files: the error is reported in the part file with ITS line (multi/util.ember:4), not the joined text\'s');
  write(path.join(G, 'multi', 'util.ember'), MULTI_UTIL_OK);
  const cm2 = await run(KIT, ['check', 'multi'], baseOpts(G));
  const pm2 = await run(KIT, ['play', 'multi', '--ticks', '3'], baseOpts(G));
  check(cm2.code === 0 && /2 files/.test(cm2.out) && pm2.code === 0, 'several files: the mended game compiles as 2 files and plays');
  // a game that is over the console's limit with its indentation is joined without it (cart_bundle.js): it compiles, and a mistake is told where it is in the person's file
  const much = (word) => { let t = ''; for (let i = 1; i <= 27; i++) t += 'fn a' + i + '(x: i64) -> i64 {\n' + '        if (x == 12345678) { return 1; }\n'.repeat(998) + '    return ' + (i === 27 ? word : 'x') + ';\n}\n'; return t; };
  write(path.join(G, 'large', 'main.ember'), 'import "much.ember";\n@on_tick\nfn tick() {\n    cls(1); a1(2);\n}\n');
  write(path.join(G, 'large', 'much.ember'), much('x'));
  const cl = await run(KIT, ['check', 'large'], baseOpts(G)), largeText = much('x');
  check(cl.code === 0 && largeText.length > 1048576, 'large: a game of ' + largeText.length + ' bytes that fits without its indentation compiles (' + cl.out.split('\n')[0] + ')');
  write(path.join(G, 'large', 'much.ember'), much('nosuch'));
  const cl2 = await run(KIT, ['check', 'large'], baseOpts(G));
  check(cl2.code === 1 && /^large\/much\.ember:27026:12: undefined name 'nosuch'/m.test(cl2.out) && fs.readFileSync(path.join(G, 'large', 'much.ember'), 'utf8') === much('nosuch'), 'large: a mistake has the line and the column of the file, and the file is not touched (' + (cl2.out.split('\n')[1] || '') + ')');
  const ps = await run(KIT, ['play', 'shader.ember', '--ticks', '20', '--sheet', 'shader.png'], baseOpts(G));
  const shaderPng = pngInfo(fs.readFileSync(path.join(G, 'shader.png')));
  check(ps.code === 0 && shaderPng && shaderPng.colours >= 3, 'shader: a game with an @shader plays and draws its picture (' + (shaderPng ? shaderPng.colours : 0) + ' colours seen)');
  const pv = await run(KIT, ['play', 'voxel.ember', '--ticks', '20', '--shots', '0,20', '--sheet', 'voxel.png'], baseOpts(G));
  const voxelPng = pngInfo(fs.readFileSync(path.join(G, 'voxel.png')));
  check(pv.code === 0 && voxelPng && voxelPng.colours >= 4 && /cost: peak [1-9]/.test(pv.out), 'block world: a vox_* game plays and draws (' + (voxelPng ? voxelPng.colours : 0) + ' colours seen, cost counted)');

  // ============================ determinism ============================
  console.log('-- determinism');
  async function determinism(kit) {
    const a = await run(kit, ['play', 'lamp.ember', '--keys', 'right 20, a 1, left 30, a 1, wait 10', '--seed', '7', '--shots', 'every:20', '--sheet', 'a.png'], baseOpts(G));
    const a2 = await run(kit, ['play', 'lamp.ember', '--keys', 'right 20, a 1, left 30, a 1, wait 10', '--seed', '7', '--shots', 'every:20', '--sheet', 'a2.png'], baseOpts(G));
    const b = await run(kit, ['play', 'lamp.ember', '--keys', 'right 20, a 1, left 30, a 1, wait 10', '--seed', '8', '--shots', 'every:20', '--sheet', 'b.png'], baseOpts(G));
    const same = a.out.replace(/a2?\.png/, 'X.png') === a2.out.replace(/a2?\.png/, 'X.png') && fs.readFileSync(path.join(G, 'a.png')).equals(fs.readFileSync(path.join(G, 'a2.png')));
    const differs = !fs.readFileSync(path.join(G, 'a.png')).equals(fs.readFileSync(path.join(G, 'b.png')));
    return { same, differs, ok: a.code === 0 };
  }
  const det = await determinism(KIT);
  check(det.ok && det.same, 'determinism: the same seed and keys give the same report and the same sheet, byte for byte');
  check(det.differs, 'determinism: another seed gives another game (the lamp is elsewhere): the check above looks at something');
  const detM = await determinism(mutant('seed', 'M._ec_set_seed(this.seed | 0);', 'M._ec_set_seed(42);'));
  check(!detM.differs, 'control: a kit that ignores --seed makes the two seeds the same (the scenario notices)');

  {
    const strip = (x) => x.out.replace(/, [\d.]+ s;/, ', T s;').replace(/a2\.png/g, 'a.png');
    const s1 = await run(KIT, ['soak', 'lamp.ember', '--runs', '3', '--ticks', '900', '--seed', '9'], baseOpts(G)), s2 = await run(KIT, ['soak', 'lamp.ember', '--runs', '3', '--ticks', '900', '--seed', '9'], baseOpts(G));
    const d = fresh('twice');
    write(path.join(d, 'game', 'main.ember'), LAMP);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'a walk': async (game, expect) => { game.hold('right 50, a 2, left 20'); console.log(game.get('lx'), game.get('px'), game.cost().peak); expect(game.get('px')).toBe(5); } };`);
    const t1 = await run(KIT, ['test'], baseOpts(d)), t2 = await run(KIT, ['test'], baseOpts(d));
    const s3 = await run(KIT, ['soak', 'lamp.ember', '--runs', '2000', '--ticks', '4000', '--seconds', '10'], baseOpts(G)), sm = (write(path.join(G, 'heavy.ember'), 'global n: i64 = 0;\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { for (i in 0..120000) { n += i & 3; } cls(n & 7); }\n'), await run(KIT, ['soak', 'heavy.ember', '--runs', '1', '--ticks', '300000', '--seconds', '1'], baseOpts(G)));
    check(/stopped after 10 seconds: \d+ of 2000 runs were played/.test(s3.out) && s3.code === 0 && sm.code === 1 && /nothing can be said yet/.test(sm.out), 'soak: ends after its seconds, tells how many runs it played, and with none played does not call the game good');
    check(s1.code === 0 && strip(s1) === strip(s2) && t1.code === 1 && /\| \d+ \d+ \d+/.test(t1.out) && t1.out === t2.out, 'determinism: soak and test say the same twice, word for word (soak: but for its seconds)');
  }

  // ============================ what the page does and the kit must do too ============================
  if (sec('-- as on the page')) {
    const d = fresh('aspage');
    write(path.join(d, 'caps.ember'), `global caps0: i64 = 0;
global caps: i64 = 0;
global dirs: i64 = 0;
global menu: i64 = 0;
global sx: i64 = 0;
@entry fn boot() -> i64 { caps0 = pad_caps(); return 1; }
@on_tick fn tick() { cls(1); caps = pad_caps(); sx = stick(0, 0); dirs = (btn(0) ? 1 : 0) + (btn(1) ? 2 : 0) + (btn(2) ? 4 : 0) + (btn(3) ? 8 : 0); menu = (btn(6) ? 1 : 0) + (btn(7) ? 1 : 0); }
`);
    const read = async (kit, keys) => ((await run(kit, ['play', 'caps.ember', '--keys', keys, '--watch', 'caps0,caps,dirs,menu,sx'], baseOpts(d))).out.match(/t\d+ (caps0=.*)/) || [])[1];
    const none = await read(KIT, 'wait 2'), stick = await read(KIT, 'ls=100/0 3'), weak = await read(KIT, 'ls=30/0 3'), up = await read(KIT, 'ls=20/-100 3'), chord = await read(KIT, 'start+select 3'), one = await read(KIT, 'start 3');
    check(none === 'caps0=384 caps=384 dirs=0 menu=0 sx=0', 'pad_caps(): a keyboard and a mouse, as the page says on a computer, from the start on (' + none + ')');
    check(stick === 'caps0=384 caps=511 dirs=2 menu=0 sx=100' && /dirs=0 .*sx=30/.test(weak) && /dirs=4 /.test(up), 'the left stick gives the directions too, past a third of its way, as the page\'s does (' + stick + ')');
    check(/menu=0/.test(chord) && /menu=1/.test(one), 'Start and Select together never reach a game (they open the console\'s menu), alone they do');
    const app = fs.readFileSync(path.join(REPO, 'web', 'console', 'app.js'), 'utf8');
    const src = app.slice(app.indexOf('  function foldDirs('), app.indexOf('  const STICK_FOLD_V ='));
    const theirs = new Function(src + '; return foldDirs;')();
    let odd = 0;
    for (let x = -127; x <= 127; x += 3) for (let y = -127; y <= 127; y += 3) for (const was of [0, 1, 2, 4, 8, 6]) if (theirs(x, y, was, 35, 21) !== K.foldStick(x, y, was)) odd++;
    check(odd === 0 && /const STICK_FOLD = 12000;/.test(app) && /const STICK_FOLD_OFF = 8800;/.test(app) && /const STICK_DEADZONE = 4096;/.test(app), 'the stick rule is the page\'s own (43,350 positions compared, ' + odd + ' differ)');
    const mm = mutant('caps', 'this.sticks ? 384 | 127 : 384', '0');
    check(/caps0=0/.test(await read(mm, 'wait 2')), 'control: without telling the game what is held, pad_caps() is 0 (the scenario notices)');
    write(path.join(d, 'slow.ember'), `global n: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { cls(1); for (i in 0..120000) { n += i & 3; } rect(n & 63, 9, 4, 4); }
`);
    const sl = await run(KIT, ['play', 'slow.ember', '--ticks', '40'], baseOpts(d)), so = await run(KIT, ['soak', 'slow.ember', '--runs', '1', '--ticks', '60'], baseOpts(d));
    check(sl.code === 0 && /SLOW: in the browser this game will not reach 60 frames a second: get most ticks under 757,575 units/.test(sl.out) && /too slow for 60 frames/.test(so.out), 'a game inside the budget but too slow for a shared link (the page runs it on the interpreter): play and soak say so (' + (sl.out.match(/peak [^;]*/) || [''])[0] + ')');
    const sm = await run(mutant('rate', 'at = c.costOf(p99, false);', 'at = c.costOf(p99, true);'), ['play', 'slow.ember', '--ticks', '40'], baseOpts(d));
    check(!/SLOW/.test(sm.out), 'control: reckoned with the compiled rate nothing would be said');
    write(path.join(d, 'gpu.ember'), SHADER.replace('cursor(4, 4);', 'cursor(4, 4); num(gpu());'));
    const gp = await run(KIT, ['play', 'gpu.ember', '--ticks', '3'], baseOpts(d)), gq = await run(KIT, ['play', 'slow.ember', '--ticks', '1'], baseOpts(d));
    check(/note: this game asks gpu\(\)/.test(gp.out) && !/gpu\(\)/.test(gq.out), 'a game that asks gpu() is told that its pictures are those without a graphics chip');
    write(path.join(d, 'first.ember'), LAMP);
    const f0 = await run(KIT, ['play', 'first.ember', '--ticks', '60', '--shots', '0,30'], baseOpts(d)), f1 = await run(KIT, ['play', 'first.ember', '--ticks', '60', '--shots', 'every:30', '--json'], baseOpts(d));
    check(/the picture at t0 is the empty screen/.test(f0.out) && JSON.parse(f1.out).shots.map((x) => x.tick).join() === '30,60', 'no picture before the first drawn frame unless it is asked for by number, and then it is explained');
    const many = await run(KIT, ['play', 'first.ember', '--ticks', '300', '--shots', 'every:5', '--json'], baseOpts(d));
    const mp = pngInfo(fs.readFileSync(path.join(d, JSON.parse(many.out).sheet)));
    check(JSON.parse(many.out).shots.length === 60 && mp.w <= 1568 && mp.h <= 1650, 'sixty pictures: the sheet shows twenty of them and stays small enough for an agent\'s eye (' + mp.w + 'x' + mp.h + ')');
    const col = await run(KIT, ['play', 'first.ember', '--ticks', '60', '--shots', 'every:15', '--columns', '2', '--sheet', 'c.png'], baseOpts(d));
    const cp = pngInfo(fs.readFileSync(path.join(d, 'c.png')));
    check(col.code === 0 && cp.w === 2 * 486 + 6 && (cp.h - 6) % (432 + 21 + 6) === 0, 'a sheet of two columns (--columns 2) for a narrow screen (' + cp.w + 'x' + cp.h + ')');
  }

  // ============================ test command: real failures ============================
  console.log('-- test: failing tests, faults, restarts, saves');
  async function testScenario(kit) {
    const d = fresh('tests');
    write(path.join(d, 'game', 'main.ember'), LAMP);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = {
  'passes': async (game, expect) => { game.hold('right', 10); expect(game.get('px')).toBe(96); },
  'fails on purpose': async (game, expect) => { game.hold('right', 10); expect(game.get('px')).toBe(5); },
};`);
    const r = await run(kit, ['test'], baseOpts(d));
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'only passes': async (game, expect) => { expect(game.get('px')).toBe(76); } };`);
    write(path.join(d, 'game', 'main.ember'), FAULT);
    const f = await run(kit, ['test'], baseOpts(d));
    return { failCode: r.code, failText: r.out, faultCode: f.code, faultText: f.out };
  }
  const ts = await testScenario(KIT);
  check(ts.failCode === 1 && /1 of 2 failed/.test(ts.failText) && /FAIL tests\/a\.test\.mjs > fails on purpose\s+expected 96 to be 5\s+\(tests\/a\.test\.mjs:3\)/.test(ts.failText) && /ok   tests\/a\.test\.mjs > passes/.test(ts.failText), 'test: a failing test is exit 1 and says what it saw, what it wanted and the line in the test file');
  const tsM = await testScenario(mutant('expect', "toBe: (x) => check(Object.is(value, x), 'to be ' + show(x)),", "toBe: (x) => check(true, 'to be ' + show(x)),"));
  check(tsM.failCode === 0, 'control: an expect that always agrees makes the failing test pass (the scenario notices)');
  {
    const d = fresh('tests-fault');
    write(path.join(d, 'game', 'main.ember'), FAULT);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'looks away': async (game, expect) => { game.wait(10); } };`);
    const r = await run(KIT, ['test'], baseOpts(d));
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'asks': async (game, expect) => { game.wait(10); expect(game.fault.message).toContain('index out of range'); expect(game.fault.tick).toBe(4); } };`);
    const r2 = await run(KIT, ['test'], baseOpts(d));
    const mutantKit = mutant('faultfail', 'if (f && !tg.faultSeen) result', 'if (false) result');
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'looks away': async (game, expect) => { game.wait(10); } };`);
    const r3 = await run(mutantKit, ['test'], baseOpts(d));
    check(r.code === 1 && /stopped with a fault at tick 4/.test(r.out) && /fault\.ember|main\.ember:7/.test(r.out), 'test: a fault the test never looked at fails it, with tick and line');
    check(r2.code === 0, 'test: a test that expects the fault and reads game.fault passes');
    check(r3.code === 0, 'control: without that rule a test that looked away passes over a fault (the scenario notices)');
  }
  {
    const d = fresh('tests-api');
    write(path.join(d, 'game', 'main.ember'), SAVER);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = {
  'saves and keeps': async (game, expect) => {
    game.press('a'); game.press('a');
    expect(game.get('best')).toBe(20);
    expect(game.saves[0]).toBe(20);
    await game.restart({ keepSaves: true });
    expect(game.get('best')).toBe(20);
    await game.restart();
    expect(game.get('best')).toBe(0);
  },
  'until': async (game, expect) => {
    const n = game.until((g) => g.get('n') >= 25, 100);
    expect(n).toBe(25);
    expect(game.tick).toBe(25);
    let said = '';
    try { game.until((g) => g.get('n') > 999, 10); } catch (e) { said = e.message; }
    expect(said).toContain('not true after 10 ticks');
  },
  'unknown value': async (game, expect) => {
    let said = '';
    try { game.get('nosuchglobal'); } catch (e) { said = e.message; }
    expect(said).toContain('no readable global');
    game.wait(1);
    expect(game.pixel(0, 0)).toBe(1);
    let px = '';
    try { game.pixel(200, 5); } catch (e) { px = e.message; }
    expect(px).toContain('160 x 144');
    expect(game.cost().peakPct).toBeLessThan(5);
    expect(game.log().length).toBe(0);
  },
};`);
    const r = await run(KIT, ['test'], baseOpts(d));
    check(r.code === 0 && /3 tests passed/.test(r.out), 'test API: press, get, saves, restart with and without keepSaves, until (and its limit), unknown values, pixel, cost, log (' + r.out.split('\n').filter((l) => /FAIL|expected|not/.test(l)).join(' | ').slice(0, 200) + ')');
    const sv = fresh('saves');
    write(path.join(sv, 'g.ember'), SAVER);
    const s1 = await run(KIT, ['play', 'g.ember', '--keys', 'a 1, wait 2, a 1', '--saves', 'keep', '--watch', 'best'], baseOpts(sv));
    const s2 = await run(KIT, ['play', 'g.ember', '--keys', 'wait 2', '--saves', 'keep', '--watch', 'best'], baseOpts(sv));
    check(/best=20/.test(s1.out) && /best=20/.test(s2.out), 'play --saves DIR: the save slots of one run are there in the next');
  }

  // ============================ soak ============================
  console.log('-- soak');
  async function soakScenario(kit) {
    const d = fresh('soak');
    write(path.join(d, 'dead.ember'), DEAD);
    write(path.join(d, 'frozen.ember'), FROZEN);
    const s = await run(kit, ['soak', 'dead.ember', '--runs', '4', '--ticks', '1200', '--seed', '3'], baseOpts(d));
    const m = /repeat: (node ember-kit\.mjs play dead\.ember --seed (\d+) --ticks (\d+) --keys (random:\d+:\d+))/.exec(s.out);
    let repeated = false;
    if (m) {
      const r = await run(kit, ['play', 'dead.ember', '--seed', m[2], '--ticks', m[3], '--keys', m[4]], baseOpts(d));
      repeated = r.code === 1 && new RegExp('FAULT at tick ' + m[3] + ':').test(r.out);
    }
    const fz = await run(kit, ['soak', 'frozen.ember', '--runs', '2', '--ticks', '400'], baseOpts(d));
    return { code: s.code, text: s.out, repeated, frozenText: fz.out, frozenCode: fz.code };
  }
  const sk = await soakScenario(KIT);
  check(sk.code === 1 && /[1-4] faults?/.test(sk.text) && /seed \d: fault at tick \d+: .*index out of range\s+at dead\.ember:6/.test(sk.text), 'soak: random players find the fault in a game with a bug (exit 1), with seed, tick and line');
  check(sk.repeated, 'soak: the repeat command it prints reproduces the fault at the same tick');
  check(/frozen picture/.test(sk.frozenText) && sk.frozenCode === 0, 'soak: a picture that never changes is reported (and is not by itself a failure)');
  const skM = await soakScenario(mutant('soakfault', 'if (g.fault) findings.push(', 'if (false) findings.push('));
  check(skM.code === 0, 'control: a soak that does not count faults passes the buggy game (the scenario notices)');

  // several workers: the same players as one worker, in one call; what is enough is said
  if (sec('-- soak with several workers')) {
    const d = fresh('soakw');
    write(path.join(d, 'dead.ember'), DEAD);
    write(path.join(d, 'lamp.ember'), LAMP);
    const T = (x) => x.out.replace(/, [\d.]+ s;/, ', T s;');
    const one = await run(KIT, ['soak', 'dead.ember', '--runs', '6', '--ticks', '600', '--seed', '3', '--workers', '1'], baseOpts(d));
    const three = await run(KIT, ['soak', 'dead.ember', '--runs', '6', '--ticks', '600', '--seed', '3', '--workers', '3'], baseOpts(d));
    check(one.code === 1 && three.code === 1 && T(one) === T(three) && /seeds 3\.\.8/.test(three.out), 'soak: three workers play the same six seeds as one and say the same, word for word (' + (T(three).split('\n')[0] || '').slice(0, 90) + ')');
    const mixed = await run(mutant('soakseeds', '      next += n;\n', ''), ['soak', 'dead.ember', '--runs', '6', '--ticks', '600', '--seed', '3', '--workers', '3'], baseOpts(d));
    check(T(mixed) !== T(one), 'control: workers that all start at the same seed say something else (the check notices)');
    const bad = await run(KIT, ['soak', 'dead.ember', '--workers', '0'], baseOpts(d));
    check(bad.code !== 0 && /--workers 1\.\.16/.test(bad.out + bad.err), 'soak: --workers 0 is refused with the range');
    const many = await run(KIT, ['soak', 'lamp.ember', '--ticks', '120', '--seconds', '100'], baseOpts(d));
    check(many.code === 0 && /40 runs of 120 ticks \(seeds 1\.\.40\)/.test(many.out) && /enough: 40 runs without a fault/.test(many.out) && /change of rules/.test(many.out), 'soak: the default is 40 runs, and it says that 40 without a fault are enough (again only after a change of rules)');
    const few = await run(KIT, ['soak', 'lamp.ember', '--runs', '4', '--ticks', '120'], baseOpts(d));
    check(few.code === 0 && /not enough yet \(4 of 40 runs\)/.test(few.out) && !/\benough: 40/.test(few.out), 'soak: four runs are called not enough yet (control for the sentence above)');
    const timed = async (kit) => { const r = await run(kit, ['soak', 'lamp.ember', '--ticks', '100000', '--seconds', '1', '--workers', '2'], baseOpts(d)); const m = /soak lamp\.ember: (\d+) runs? of 100,000 ticks/.exec(r.out); return { r, n: m ? Number(m[1]) : 0 }; };
    const tm = await timed(KIT);
    check(tm.r.code === 0 && tm.n >= 10 && tm.n < 40 && /enough: \d+ runs without a fault \(that many fit in 1 seconds here\)/.test(tm.r.out), 'soak: with no --runs the time is the measure: as many as fit (at least 10), and it says how many (' + tm.n + ')');
    const tmM = await timed(mutant('soakmin', ' || played < minRuns); i++) {', '); i++) {'));
    check(tmM.n < 10, 'control: without the minimum a one-second soak plays fewer than 10 runs (the check notices: ' + tmM.n + ')');
    const sick = await run(KIT, ['soak', 'dead.ember', '--ticks', '1200', '--seconds', '100'], baseOpts(d));
    check(sick.code === 1 && !/enough: /.test(sick.out.replace(/not enough yet/g, '')), 'soak: a game with a fault is never called enough');
  }

  // the place of a picture
  {
    const W = 160, H = 144;
    const pic = (f) => { const rgb = new Uint8Array(W * H * 3); for (let y = 0; y < H; y++) for (let x = 0; x < W; x++) { const c = f(x, y); const i = (y * W + x) * 3; rgb[i] = c[0]; rgb[i + 1] = c[1]; rgb[i + 2] = c[2]; } return { tick: 60, w: W, h: H, rgb }; };
    const noise = (x, y) => { const v = ((x * 73856093) ^ (y * 19349663)) >>> 0; return [(v >> 3) & 255, (v >> 7) & 255, (v >> 11) & 255]; };
    const camo = K.pictureNotes([pic(noise), pic((x, y) => noise(x + 5, y + 9))]);
    check(camo.length === 1 && /same kind of pattern covers at least \d+ percent of the picture in every shot/.test(camo[0]) && /place/i.test(camo[0]), 'play: one pattern over the whole picture in every shot is named (and the fix is a place)');
    const placed = K.pictureNotes([pic((x, y) => (y < 70 ? [20, 30, 90] : y < 72 ? [200, 200, 200] : noise(x, y))), pic((x, y) => (y < 70 ? [20, 30, 90] : noise(x, y + 3)))]);
    check(placed.length === 0, 'play: a sky and a horizon with a pattern as the ground is not flagged (control: the same pattern over everything is)');
    const sometimes = K.pictureNotes([pic(noise), pic(() => [20, 30, 90])]);
    check(sometimes.every((n) => !/same kind of pattern/.test(n)), 'play: the pattern note needs it in EVERY shot, not in one');
    const empty = K.pictureNotes([pic(() => [10, 10, 40])]);
    check(empty.length === 1 && /almost empty/.test(empty[0]), 'play: a picture of one colour is called almost empty');
    const some = K.pictureNotes([pic((x, y) => (x > 40 && x < 120 && y > 40 && y < 100 ? [250, 200, 0] : [10, 10, 40]))]);
    check(some.length === 0, 'play: a picture with a shape in it is not called empty (control)');
    const tick0 = K.pictureNotes([{ ...pic(() => [0, 0, 0]), tick: 0 }]);
    check(tick0.length === 0, 'play: the picture at tick 0 (before the first draw) says nothing');
  }
  {
    const real = K.linkSentence('https://ember.example', 'https://ember.example/?cart=lamp'), here = K.linkSentence('http://127.0.0.1:8080', 'http://127.0.0.1:8080/?cart=lamp');
    check(/Your friends can open this link/.test(real) && !/only here/.test(real) && /only here/.test(here) && !/Your friends can open this link/.test(here), 'publish: on the real site the sentence says "your friends can open this link"; a copy on this computer says it opens only here');
  }

  // ============================ sticks and the Plus buttons ============================
  if (sec('-- sticks and Plus buttons: soak, play, tests')) {
    // faults only when the left stick is pushed right AND L2 is held: a player with the classic buttons never finds it
    const PLUS_BUG = `global a: i64[4];
global n: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() {
    n += 1;
    if (stick(0, 0) > 100 && btn(12) && n > 50) { a[n % 100 + 4] = 1; }
    cls(1); color(15); rect(n % 150, 60, 8, 8);
}
`;
    const d = fresh('plus');
    write(path.join(d, 'plus.ember'), PLUS_BUG);
    write(path.join(d, 'classic.ember'), LAMP);
    const auto = await run(KIT, ['soak', 'plus.ember', '--runs', '8', '--ticks', '1500', '--seed', '5'], baseOpts(d));
    check(auto.code === 1 && /pad: Plus .*chosen from the game/.test(auto.out) && /fault at tick \d+: .*index out of range/.test(auto.out), 'soak: a game that reads a stick and L2 gets the Plus player by itself, and it finds the fault that needs both (exit 1)');
    const pocket = await run(KIT, ['soak', 'plus.ember', '--runs', '8', '--ticks', '1500', '--seed', '5', '--pad', 'pocket'], baseOpts(d));
    check(pocket.code === 0 && /pad: Pocket/.test(pocket.out) && /no faults/.test(pocket.out), 'control: with --pad pocket (buttons only) the same soak does not find it');
    const classic = await run(KIT, ['soak', 'classic.ember', '--runs', '2', '--ticks', '300'], baseOpts(d));
    check(/pad: Pocket.*chosen from the game/.test(classic.out), 'soak: a game that reads no stick and no Plus button keeps the classic player (so findings of older kits repeat as before)');
    const m = /repeat: (node ember-kit\.mjs play plus\.ember --seed (\d+) --ticks (\d+) --keys (random:\d+:\d+:plus) --pad plus)/.exec(auto.out);
    check(!!m, 'the soak finding prints a repeat command that names the Plus player and the Plus pad');
    if (m) {
      const again = await run(KIT, ['play', 'plus.ember', '--seed', m[2], '--ticks', m[3], '--keys', m[4], '--pad', 'plus'], baseOpts(d));
      check(again.code === 1 && new RegExp('FAULT at tick ' + m[3] + ':').test(again.out), 'the printed command repeats the fault at the same tick (' + m[3] + ')');
      const noPad = await run(KIT, ['play', 'plus.ember', '--seed', m[2], '--ticks', m[3], '--keys', m[4]], baseOpts(d));
      check(noPad.code === 1, 'random:SEED:TICKS:plus alone also repeats (the sticks switch the pad on by themselves, as on the page)');
    }
    const old = await import(pathToFileURL(KIT).href);
    const a = JSON.stringify(old.randomPlayer(5, 2000)), b = JSON.stringify(old.randomPlayer(5, 2000, { plus: false }));
    check(a === b && old.randomPlayer(5, 2000, { plus: true }).some((f) => f.axes.some(Boolean)) && old.randomPlayer(5, 2000).every((f) => !f.axes.some(Boolean)), 'the classic random player is unchanged and uses no stick; the Plus player does');
    const kinds = new Set();
    for (const f of old.randomPlayer(9, 6000, { plus: true })) for (const n of ['l', 'r', 'l2', 'r2', 'l3', 'r3', 'x', 'y']) if (f.mask & (1 << old.BUTTON_BITS[n])) kinds.add(n);
    check(kinds.size === 8, 'the Plus player presses L R L2 R2 L3 R3 X Y (' + [...kinds].join(' ') + ')');
    write(path.join(d, 'tests', 'p.test.mjs'), `export const pad = 'plus';
export const game = '../plus.ember';
export const tests = {
  'stick and L2 in a script': async (game, expect) => {
    game.hold('ls=127/0 3'); expect(game.tick).toBe(3);
    game.stick(-100, 20, 2); game.aim(0, -90, 2);
    expect(game.g.capsOverride).toBe(511);
    game.pad('pocket'); expect(game.g.capsOverride).toBe(384); game.pad('plus');
    let said = ''; try { game.pad('huge'); } catch (e) { said = e.message; }
    expect(said).toContain('pocket');
    game.hold('ls=127/0+l2', 1);
    expect(game.fault).toBeFalsy();
    game.hold('l2', 3); game.hold('ls=127/0+l2', 40);
    expect(game.fault.message).toContain('index out of range');
  },
};`);
    const tr = await run(KIT, ['test'], baseOpts(d));
    check(tr.code === 0 && /1 test passed/.test(tr.out), 'test: stick(), aim(), pad(), export const pad, hold("ls=127/0", n) with a number, and L2 reach the game (' + tr.out.split('\n').filter((l) => /FAIL|expected|cannot|not/.test(l)).join(' | ').slice(0, 200) + ')');
    const bad = await run(KIT, ['play', 'plus.ember', '--pad', 'huge'], baseOpts(d));
    check(bad.code === 2 && /"pocket".*"plus"/.test(bad.err), 'play --pad with something else says what is meant');
  }

  // ============================ a saves file in the page's format, and the regions of an endless world ============================
  if (sec('-- saves file: the worlds file of the page, regions of an endless world')) {
    const LAND = `// @cart.title: Tiny Land
global seed: i64 = 777;
global probe: i64 = 0;
global placed: i64 = 0;
@land
fn make(x0: i64, z0: i64) {
    for (let mut x: i64 = x0; x < x0 + 16; x += 1) {
        for (let mut z: i64 = z0; z < z0 + 16; z += 1) {
            vox_box(at(x, 0, z), at(x, 18, z), 1, -1);
            vox_set(x, 19, z, 2);
        }
    }
}
@far
fn look(x: i64, z: i64) -> i64 { return far(20, 2); }
@entry
fn boot() {
    vox_block(1, 0, 0, 0);
    vox_block(2, 0, 0, 0);
    vox_block(7, 0, 0, 0);
    vox_sky(6, 7, 0, 0);
    vox_endless(seed);
}
@on_tick
fn tick() {
    vox_cam(3 * 256 + 128, 40 * 256, 3 * 256 + 128);
    vox_look(0, 0, 24, 0);
    if (btnp(4)) { vox_set(3, 20, 3, 7); placed += 1; save(0, placed); }
    probe = vox_get(3, 20, 3);
}
`;
    const d = fresh('land');
    write(path.join(d, 'land.ember'), LAND);
    const first = await run(KIT, ['play', 'land.ember', '--keys', 'wait 5, a 1, wait 100', '--watch', 'probe,placed', '--saves', 'world.txt'], baseOpts(d));
    check(first.code === 0 && /probe=7 placed=1/.test(first.out), 'play --saves FILE: a block placed in an endless world is there (' + (/probe=\S+ placed=\S+/.exec(first.out) || [''])[0] + ')');
    const text = fs.readFileSync(path.join(d, 'world.txt'), 'utf8');
    const WF = require(path.join(REPO, 'web', 'console', 'world_file.js'));
    const rd = WF.read(text);
    check(rd.ok && rd.file.title === 'Tiny Land' && rd.file.regions.length >= 1 && rd.file.slots[0] === 1 && rd.file.id === 'my_tiny_land' && rd.file.origin === 'local', 'the file is a worlds file that the PAGE\'s own reader accepts: title, ' + (rd.ok ? rd.file.regions.length : 0) + ' region(s), the small slot, the cart id ' + (rd.ok ? rd.file.id : rd.error));
    const second = await run(KIT, ['play', 'land.ember', '--keys', 'wait 40', '--watch', 'probe,placed', '--saves', 'world.txt'], baseOpts(d));
    check(/probe=7 placed=0/.test(second.out), 'a second play with the same file: the grown world is there (the block is back at tick 40, the game\'s own counter restarted)');
    const without = await run(KIT, ['play', 'land.ember', '--keys', 'wait 40', '--watch', 'probe,placed'], baseOpts(d));
    check(/probe=0 placed=0/.test(without.out), 'control: the same play without --saves starts the world afresh (the block is not there)');
    const third = await run(KIT, ['play', 'land.ember', '--keys', 'wait 40', '--watch', 'probe', '--saves', 'world.txt'], baseOpts(d));
    const rd3 = WF.read(fs.readFileSync(path.join(d, 'world.txt'), 'utf8'));
    check(/probe=7/.test(third.out) && rd3.ok && rd3.file.regions.length === rd.file.regions.length && rd3.file.slots[0] === 1, 'playing on and writing again keeps what the file held (regions and the small slot)');
    // the folder form of older kits goes on working beside it
    const olddir = await run(KIT, ['play', 'land.ember', '--keys', 'a 1, wait 3', '--saves', 'oldsaves'], baseOpts(d));
    check(olddir.code === 0 && fs.existsSync(path.join(d, 'oldsaves', 'slots.json')), '--saves with a name that has no dot is still a folder (slots.json), as in kit 1.2');
    // a file of the page's Saves panel (ember-pocket-saves) is read: its slots start the game
    const SF = require(path.join(REPO, 'web', 'console', 'saves.js'));
    fs.writeFileSync(path.join(d, 'panel.json'), JSON.stringify({ format: 'ember-pocket-saves', version: 1, saved: '2027-01-01T10:00:00.000Z', carts: [{ id: 'my_tiny_land', origin: 'local', slots: [5, 0, 0] }] }));
    const panel = await run(KIT, ['play', 'land.ember', '--keys', 'wait 2', '--saves', 'panel.json', '--watch', 'placed'], baseOpts(d));
    check(panel.code === 0 && !/Could not|neither/.test(panel.out + panel.err), 'a save file of the page\'s Saves panel is read too (' + (panel.err.split('\n').find((l) => /ember-kit:/.test(l)) || 'ok') + ')');
    fs.writeFileSync(path.join(d, 'junk.txt'), 'this is not a save file');
    const junk = await run(KIT, ['play', 'land.ember', '--keys', 'wait 2', '--saves', 'junk.txt'], baseOpts(d));
    check(junk.code === 2 && /neither a worlds file .* nor a save file of the page/.test(junk.err) && /exported from the page/.test(junk.err), 'a file that is none of the two says so, and what to use instead (exit 2, nothing overwritten: ' + fs.readFileSync(path.join(d, 'junk.txt'), 'utf8').slice(0, 12) + ')');
    const cut = text.slice(0, text.length - 5);
    fs.writeFileSync(path.join(d, 'cut.txt'), cut);
    const cutRun = await run(KIT, ['play', 'land.ember', '--keys', 'wait 2', '--saves', 'cut.txt'], baseOpts(d));
    check(cutRun.code === 2 && /neither/.test(cutRun.err) && /cut off|not whole|END/i.test(cutRun.err), 'a worlds file that is cut off is refused whole (the page\'s reader says why)');
    const out = await run(KIT, ['play', 'land.ember', '--keys', 'wait 2', '--saves', '../outside.txt'], baseOpts(d));
    check(out.code === 2 && /outside the project folder|goes up with/.test(out.err), '--saves outside the project folder is refused');
    // tests: restart keeps the world
    write(path.join(d, 'tests', 'w.test.mjs'), `export const game = '../land.ember';
export const tests = {
  'the world grows and stays': async (game, expect) => {
    game.wait(3); game.press('a'); game.wait(60);
    expect(game.get('probe')).toBe(7);
    await game.restart({ keepSaves: true });
    game.wait(30);
    expect(game.get('probe')).toBe(7);
    expect(game.get('placed')).toBe(0);
    await game.restart();
    game.wait(30);
    expect(game.get('probe')).toBe(0);
  },
};`);
    const tr = await run(KIT, ['test'], baseOpts(d));
    check(tr.code === 0 && /1 test passed/.test(tr.out), 'test: restart({ keepSaves: true }) keeps the grown world, restart() does not (' + tr.out.split('\n').filter((l) => /FAIL|expected|not/.test(l)).join(' | ').slice(0, 200) + ')');
    const mut = mutant('regions-off', "if (typeof M._ec_reg_attach === 'function' && typeof M._ec_reg_pull === 'function') { this.regions = new RegionHost", "if (false) { this.regions = new RegionHost");
    const trM = await run(mut, ['test'], baseOpts(d));
    check(trM.code === 1, 'control: a kit that does not keep the regions loses the world in that test (the test notices)');
  }

  // ============================ fields of structs ============================
  if (sec('-- get("boats[2].x"): fields of structs')) {
    const BOATS = `struct Vec { x: i64; y: i64; }
struct Boat { pos: Vec; hp: i32; alive: bool; cells: i64[3]; }
global boats: Boat[4];
global hero: Boat;
global t: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { t += 1; boats[2].pos.x = t * 3; boats[2].hp = 7; boats[3].cells[1] = -4; hero.pos.y = 9; hero.alive = true; cls(1); }
`;
    const d = fresh('structs');
    write(path.join(d, 'boats.ember'), BOATS);
    write(path.join(d, 'tests', 's.test.mjs'), `export const game = '../boats.ember';
export const tests = {
  'fields': async (game, expect) => {
    game.wait(5);
    expect(game.get('boats[2].pos.x')).toBe(15);
    expect(game.get('boats[2].hp')).toBe(7);
    expect(game.get('boats[3].cells[1]')).toBe(-4);
    expect(game.get('hero.pos.y')).toBe(9);
    expect(game.get('hero.alive')).toBe(1);
    expect(game.get('boats[0].hp')).toBe(0);
    game.wait(5);
    expect(game.get('boats[2].pos.x')).toBe(30);
    let said = '';
    try { game.get('boats[2].nope'); } catch (e) { said = e.message; }
    expect(said).toContain('no readable field');
    let whole = '';
    try { game.get('hero'); } catch (e) { whole = e.message; }
    expect(whole).toContain('no readable global');
  },
};`);
    const r = await run(KIT, ['test'], baseOpts(d));
    check(r.code === 0 && /1 test passed/.test(r.out), 'test: get() reads fields of structs: boats[2].pos.x, boats[3].cells[1], hero.pos.y, hero.alive (' + r.out.split('\n').filter((l) => /FAIL|expected|not|no readable/.test(l)).join(' | ').slice(0, 260) + ')');
    const pw = await run(KIT, ['play', 'boats.ember', '--keys', 'wait 4', '--watch', 'boats[2].pos.x,hero.pos.y'], baseOpts(d));
    check(/boats\[2\]\.pos\.x=12 hero\.pos\.y=9/.test(pw.out), 'play --watch reads fields too (' + (/t\d+ .*/.exec(pw.out) || [''])[0] + ')');
  }

  // ============================ the site and the network ============================
  console.log('-- the site misbehaving, damaged downloads, offline');
  async function startPageScenario(kit) {
    const s = await serve(SITE_DIR, { hide: ['agent/manifest.json'] });
    const r = await run(kit, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s.url });
    await s.close();
    return r.code === 3 && /web page, not the kit manifest/.test(r.err);
  }
  check(await startPageScenario(KIT), 'start page: the site answering 200 with its start page for the manifest is recognised ("a web page, not the kit manifest"), exit 3');
  check(!(await startPageScenario(mutant('startpage', "if (/^\\s*</.test(text)) throw new KitError('This address answered with a web page, not the kit manifest. Is it the Ember Pocket site, and is it a version that has the agent kit?', 3);", ''))), 'control: without that test the message is another one (the scenario notices)');
  async function missingFileScenario(kit) {
    const s = await serve(SITE_DIR, { hide: ['cart_share.js'] });
    const r = await run(kit, ['link', '--full', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s.url });
    await s.close();
    return r.code === 3 && /damaged or is not the file the manifest lists/.test(r.err) && !/SyntaxError|unexpected problem/.test(r.err);
  }
  check(await missingFileScenario(KIT), 'start page: a listed file that is missing (the site sends the start page) does not match its SHA-256 and is not used');
  async function damagedScenario(kit) {
    const s = await serve(SITE_DIR, { corrupt: ['cart_bundle.js'] });
    const c = fresh('cache');
    const r = await run(kit, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: c, site: s.url });
    await s.close();
    return r.code === 3 && /damaged/.test(r.err) && !fs.existsSync(path.join(c, '127.0.0.1_' + new URL(s.url).port, 'cart_bundle.js'));
  }
  check(await damagedScenario(KIT), 'damaged download: a file with one changed byte is refused, exit 3, and it is not kept in the cache');
  check(!(await damagedScenario(mutant('sha', 'sha256(buf) === want.sha256', 'true'))), 'control: without the SHA-256 check the damaged file is used (the scenario notices)');
  async function liarScenario(kit) {
    const s = await serve(SITE_DIR, { manifest: (b) => { const m = JSON.parse(b); m.files['../evil.js'] = { bytes: 1, sha256: 'a'.repeat(64) }; return JSON.stringify(m); } });
    const r = await run(kit, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s.url });
    await s.close();
    return r.code === 3 && /bad entry/.test(r.err);
  }
  check(await liarScenario(KIT), 'a manifest that names "../evil.js" is refused (nothing is written outside the cache)');
  check(!(await liarScenario(mutant('liar', " || !/^[A-Za-z0-9_.-]+(\\/[A-Za-z0-9_.-]+)*$/.test(rel) || rel.split('/').includes('..')", ''))), 'control: without that test a path out of the cache is accepted (the scenario notices)');
  {
    const s = await serve(SITE_DIR, { manifest: '{"format":"other"}' });
    const r = await run(KIT, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s.url });
    const s2 = await serve(SITE_DIR, { manifest: '{ not json' });
    const r2 = await run(KIT, ['check', path.join(G, 'lamp.ember')], { cwd: G, cache: fresh('cache'), site: s2.url });
    await s.close(); await s2.close();
    check(r.code === 3 && /not in the expected format/.test(r.err) && r2.code === 3 && /damaged/.test(r2.err), 'a manifest of another format or one that is not JSON is refused with a plain message');
  }
  // offline: the cache of the first online run, the server down, and --offline with the server up
  {
    const c = fresh('cache');
    const d = fresh('offline');
    write(path.join(d, 'lamp.ember'), LAMP);
    const online = await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5'], { cwd: d, cache: c, site: SITE });
    const s = await serve(SITE_DIR, {});
    const c2 = fresh('cache');   // the cache is kept per site address: this one belongs to the server that is about to go away
    await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5'], { cwd: d, cache: c2, site: s.url });
    await s.close();   // nothing listens there any more: the connection is refused
    const down = await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5'], { cwd: d, cache: c2, site: s.url });
    const strip = (t) => t.replace(/\.ember-kit[^\s,]*/g, '');
    check(online.code === 0 && online.err.includes('downloading'), 'offline: the first run downloads the engine and says what it fetches (' + (online.err.match(/downloading/g) || []).length + ' downloads)');
    const mark = live.log.length;
    const offline = await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5', '--offline'], { cwd: d, cache: c, site: SITE });
    check(offline.code === 0 && strip(offline.out) === strip(online.out) && live.log.length === mark, 'offline: --offline runs from the cache with the same result and without one request to the site');
    check(down.code === 0 && strip(down.out) === strip(online.out) && /kept from the last run/.test(down.err), 'offline: a site that is down: the cache is used, with the same result, and it says so');
    const empty = await run(KIT, ['play', 'lamp.ember', '--offline'], { cwd: d, cache: fresh('cache'), site: SITE });
    check(empty.code === 3 && /Offline and nothing is kept/.test(empty.err), 'offline: with nothing in the cache it says to connect once (exit 3)');
    const mutOff = mutant('offline', 'if (!this.offline) {', 'if (true) {');
    const mark2 = live.log.length;
    await run(mutOff, ['play', 'lamp.ember', '--keys', 'right 5', '--offline'], { cwd: d, cache: c, site: SITE });
    check(live.log.length > mark2, 'control: a kit that ignores --offline asks the site (the scenario notices)');
    const warm = await run(KIT, ['play', 'lamp.ember', '--keys', 'right 5'], { cwd: d, cache: c, site: SITE });
    check(warm.code === 0 && !/downloading/.test(warm.err), 'a second online run downloads nothing again (only the small manifest is asked)');
  }
  // an old engine without ec_watch
  async function oldEngineScenario(kit) {
    const copy = fresh('oldsite');
    const sd = path.join(copy, 'site');
    fs.cpSync(SITE_DIR, sd, { recursive: true });
    const stub = fs.readFileSync(path.join(SITE_DIR, 'ember_console.js'), 'utf8') + ';module.exports = ((f) => async (o) => { const M = await f(o); delete M._ec_watch; delete M._ec_watch_buffer; return M; })(module.exports);\n';
    fs.writeFileSync(path.join(sd, 'ember_console.js'), stub);
    const mf = JSON.parse(fs.readFileSync(path.join(sd, 'agent', 'manifest.json'), 'utf8'));
    mf.files['ember_console.js'] = { bytes: Buffer.byteLength(stub), sha256: sha(Buffer.from(stub)) };
    fs.writeFileSync(path.join(sd, 'agent', 'manifest.json'), JSON.stringify(mf));
    const s = await serve(sd);
    const d = fresh('oldeng');
    write(path.join(d, 'g.ember'), LAMP);
    const pl = await run(kit, ['play', 'g.ember', '--keys', 'right 3', '--watch', 'px'], { cwd: d, cache: fresh('cache'), site: s.url });
    const ck = await run(kit, ['check', 'g.ember'], { cwd: d, cache: fresh('cache'), site: s.url });
    await s.close();
    return { play: pl, check: ck };
  }
  const oe = await oldEngineScenario(KIT);
  check(oe.check.code === 0 && oe.play.code === 0 && /px=\? \(This engine is too old to read game values/.test(oe.play.out), 'old engine: a module without ec_watch still plays and checks; reading values says it is too old and what to run');
  {
    const d = fresh('oldeng2');
    write(path.join(d, 'game', 'main.ember'), LAMP);
    write(path.join(d, 'tests', 'a.test.mjs'), `export const tests = { 'reads': async (game, expect) => { expect(game.get('px')).toBe(76); } };`);
    const copy = fresh('oldsite2');
    const sd = path.join(copy, 'site');
    fs.cpSync(SITE_DIR, sd, { recursive: true });
    const stub = fs.readFileSync(path.join(SITE_DIR, 'ember_console.js'), 'utf8') + ';module.exports = ((f) => async (o) => { const M = await f(o); delete M._ec_watch; delete M._ec_watch_buffer; return M; })(module.exports);\n';
    fs.writeFileSync(path.join(sd, 'ember_console.js'), stub);
    const mf = JSON.parse(fs.readFileSync(path.join(sd, 'agent', 'manifest.json'), 'utf8'));
    mf.files['ember_console.js'] = { bytes: Buffer.byteLength(stub), sha256: sha(Buffer.from(stub)) };
    fs.writeFileSync(path.join(sd, 'agent', 'manifest.json'), JSON.stringify(mf));
    const s = await serve(sd);
    const r = await run(KIT, ['test'], { cwd: d, cache: fresh('cache'), site: s.url });
    const mutOld = mutant('oldengine', "if (typeof M._ec_watch !== 'function') throw", 'if (false) throw');
    const r2 = await run(mutOld, ['test'], { cwd: d, cache: fresh('cache'), site: s.url });
    await s.close();
    check(r.code === 1 && /too old to read game values/.test(r.out) && /update/.test(r.out), 'old engine: a test that reads a value fails with "too old to read game values" and the command to run');
    check(!/too old to read game values/.test(r2.out), 'control: without that message the failure is something else (the scenario notices)');
  }
  // too long for a link
  async function bigLink(kit) {
    const d = fresh('biglink');
    let noise = '';
    const r = crypto.createHash('sha256');
    for (let i = 0; i < 1400; i++) { r.update(String(i)); noise += '// ' + r.copy().digest('hex') + r.copy().digest('hex').slice(0, 20) + '\n'; }
    write(path.join(d, 'g.ember'), LAMP + noise);
    const x = await run(kit, ['link', '--full', 'g.ember'], baseOpts(d));
    return x;
  }
  const bl = await bigLink(KIT);
  check(bl.code === 1 && /too long for the web app to open|too large for a link/.test(bl.out), 'link: a game too long for a link says so and what to do instead (exit 1)');
  const blM = await bigLink(mutant('biglink', "if (tier === 'big' || url.length > Share.READ_FRAGMENT_MAX) return", 'if (false) return'));
  check(blM.code === 0, 'control: without that test a link the page cannot open is handed out (the scenario notices)');

  {
    const o = await run(KIT, ['link', '--full', 'multi'], baseOpts(G)), o1 = await run(KIT, ['link', '--full', 'lamp.ember'], baseOpts(G)), o2 = await run(KIT, ['link', '--full', 'bad.ember'], baseOpts(G));
    const Share = require(path.join(SITE_DIR, 'cart_share.js')), names = (x) => Object.keys(Share.decodeHash(/#share=\S+/.exec(x.out)[0]).project.files).join();
    check(names(o) === 'main.ember,util.ember' && names(o1) === 'main.ember', 'link: a game\'s link carries the files it imports, and not the other games that lie beside it (' + names(o1) + ')');
    check(o2.code === 1 && /does not compile, so there is no link/.test(o2.out) && !/#share/.test(o2.out), 'link: a game that does not compile gets no link, but its problems');
  }

  // ============================ update ============================
  if (sec('-- update')) {
    const d = fresh('update');
    fs.copyFileSync(KIT, path.join(d, 'ember-kit.mjs'));
    const c = fresh('cache');
    await run(path.join(d, 'ember-kit.mjs'), ['init'], { cwd: d, cache: c, site: SITE });
    fs.writeFileSync(path.join(d, '.claude', 'skills', 'ember-language', 'SKILL.md'), 'edited by the person\n');
    fs.writeFileSync(path.join(d, '.agents', 'skills', 'ember-console', 'SKILL.md'), 'old copy of a skill\n');
    const installed = JSON.parse(fs.readFileSync(path.join(d, '.ember-kit', 'installed.json'), 'utf8'));
    installed.files['.agents/skills/ember-console/SKILL.md'] = sha(Buffer.from('old copy of a skill\n'));   // as if written by an older init
    fs.writeFileSync(path.join(d, '.ember-kit', 'installed.json'), JSON.stringify(installed));
    const u = await run(path.join(d, 'ember-kit.mjs'), ['update'], { cwd: d, cache: c, site: SITE });
    check(u.code === 0 && /update: \d+ files checked/.test(u.out) && /updated \.agents\/skills\/ember-console\/SKILL\.md/.test(u.out), 'update: a skill the kit wrote and nobody changed is brought up to date');
    check(/kept \.claude\/skills\/ember-language\/SKILL\.md \(you changed it\)/.test(u.out) && fs.readFileSync(path.join(d, '.claude', 'skills', 'ember-language', 'SKILL.md'), 'utf8') === 'edited by the person\n', 'update: a skill the person changed is kept as it is, and it says so');
  }

  // ============================ MCP: the whole conversation ============================
  if (sec('-- the MCP conversation')) {
    const d = fresh('mcp');
    fs.copyFileSync(KIT, path.join(d, 'ember-kit.mjs'));
    await run(path.join(d, 'ember-kit.mjs'), ['init'], { cwd: d, cache, site: SITE });
    write(path.join(d, 'game', 'bad.ember'), BAD);
    const s = mcpSession(path.join(d, 'ember-kit.mjs'), { cwd: d, cache, site: SITE });
    const init = await s.call({ jsonrpc: '2.0', id: 1, method: 'initialize', params: { protocolVersion: '2025-06-18', capabilities: { roots: {} }, clientInfo: { name: 'test-client', version: '0' } } });
    check(init.id === 1 && init.result.protocolVersion === '2025-06-18' && init.result.serverInfo.name === 'ember' && init.result.capabilities.tools && typeof init.result.instructions === 'string', 'mcp: initialize answers with the version asked for, the server name, tools capability and instructions');
    check(init.result.instructions.length < 4096 && /^Tools to make, run and test games for the Ember Pocket/.test(init.result.instructions), 'mcp: the instructions are under 4,096 characters and begin by saying what the server is for (' + init.result.instructions.length + ')');
    s.send({ jsonrpc: '2.0', method: 'notifications/initialized' });
    s.send({ jsonrpc: '2.0', method: 'notifications/cancelled', params: { requestId: 99 } });
    const list = await s.call({ jsonrpc: '2.0', id: 2, method: 'tools/list' });
    check(s.lines.length === 2, 'mcp: notifications get no answer (two lines so far: initialize and tools/list)');
    const names = list.result.tools.map((t) => t.name);
    check(JSON.stringify(names) === JSON.stringify(['ember_check', 'ember_play', 'ember_test', 'ember_soak', 'ember_live', 'ember_music', 'ember_docs', 'ember_link']) && list.result.tools.every((t) => t.inputSchema.type === 'object' && t.description.length > 30 && t.description.length < 1200), 'mcp: tools/list has the seven tools, each with a description and an object schema');
    const ping = await s.call({ jsonrpc: '2.0', id: 3, method: 'ping' });
    check(ping.id === 3 && JSON.stringify(ping.result) === '{}', 'mcp: ping answers {}');
    const chk = await s.call({ jsonrpc: '2.0', id: 4, method: 'tools/call', params: { name: 'ember_check', arguments: { path: 'game' } } });
    check(chk.result.isError === false && /ok/.test(chk.result.content[0].text), 'mcp: ember_check of the first game is not an error');
    const chkBad = await s.call({ jsonrpc: '2.0', id: 5, method: 'tools/call', params: { name: 'ember_check', arguments: { path: 'game/bad.ember' } } });
    check(chkBad.result.isError === true && /game\/bad\.ember:4:5: unknown function 'rectt'/.test(chkBad.result.content[0].text), 'mcp: a game that does not compile is a tool result with isError and the problem, not a protocol error');
    const play = await s.call({ jsonrpc: '2.0', id: 6, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game', keys: 'right 30, up 10', shots: '0,20,40', watch: 'px,py' } } });
    const img = play.result.content.find((c) => c.type === 'image');
    check(play.result.isError === false && play.result.content[0].type === 'text' && /watch:/.test(play.result.content[0].text) && /t40 px=\d+ py=\d+/.test(play.result.content[0].text), 'mcp: ember_play gives the report as text, with the watched values');
    const decoded = img ? pngInfo(Buffer.from(img.data, 'base64')) : null;
    check(!!img && img.mimeType === 'image/png' && decoded && decoded.w > 1000 && decoded.colours >= 3, 'mcp: ember_play gives the contact sheet as image content (base64 PNG, image/png), which decodes (' + (decoded ? decoded.w + 'x' + decoded.h : 'none') + ')');
    check(play.result.content[0].text.length < 1500, 'mcp: the text of a result is short (' + play.result.content[0].text.length + ' characters)');
    const play2 = await s.call({ jsonrpc: '2.0', id: 7, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game', keys: 'a 1', pictures: 'none' } } });
    check(play2.result.content.length === 1, 'mcp: pictures "none" sends text only');
    const test = await s.call({ jsonrpc: '2.0', id: 8, method: 'tools/call', params: { name: 'ember_test', arguments: {} } });
    check(test.result.isError === false && /4 tests passed/.test(test.result.content[0].text), 'mcp: ember_test runs tests/*.test.mjs');
    const soak = await s.call({ jsonrpc: '2.0', id: 9, method: 'tools/call', params: { name: 'ember_soak', arguments: { path: 'game', runs: 2, ticks: 300 } } });
    check(soak.result.isError === false && /soak game\/main\.ember: 2 runs/.test(soak.result.content[0].text), 'mcp: ember_soak');
    const docs = await s.call({ jsonrpc: '2.0', id: 10, method: 'tools/call', params: { name: 'ember_docs', arguments: { query: 'beep' } } });
    check(docs.result.isError === false && /beep\(/.test(docs.result.content[0].text), 'mcp: ember_docs');
    const link = await s.call({ jsonrpc: '2.0', id: 11, method: 'tools/call', params: { name: 'ember_link', arguments: { full: true } } });
    const link2 = await s.call({ jsonrpc: '2.0', id: 111, method: 'tools/call', params: { name: 'ember_link', arguments: {} } });
    check(link.result.isError === false && /#share=1\./.test(link.result.content[0].text) && link2.result.isError === false && !/#share=/.test(link2.result.content[0].text) && /play\.html/.test(link2.result.content[0].text), 'mcp: ember_link with no path finds game/main.ember; a long address comes whole only with full, else as play.html');
    const unknown = await s.call({ jsonrpc: '2.0', id: 12, method: 'tools/call', params: { name: 'ember_nothing', arguments: {} } });
    check(unknown.error && unknown.error.code === -32602, 'mcp: an unknown tool is the error -32602');
    const nomethod = await s.call({ jsonrpc: '2.0', id: 13, method: 'resources/list' });
    check(nomethod.error && nomethod.error.code === -32601 && nomethod.id === 13, 'mcp: an unknown method is the error -32601 with the id of the request');
    s.send('this is not json');
    await new Promise((r) => setTimeout(r, 400));
    const parseErr = JSON.parse(s.lines[s.lines.length - 1]);
    check(parseErr.error && parseErr.error.code === -32700 && parseErr.id === null, 'mcp: a line that is not JSON is -32700 with id null, and the server goes on');
    const batch = [{ jsonrpc: '2.0', id: 20, method: 'ping' }, { jsonrpc: '2.0', id: 21, method: 'ping' }];
    const before = s.lines.length;
    s.send(batch);
    await new Promise((r) => setTimeout(r, 500));
    check(s.lines.length === before + 2 && JSON.parse(s.lines[before]).id === 20 && JSON.parse(s.lines[before + 1]).id === 21, 'mcp: a batch of two requests is answered in order');
    const badArgs = await s.call({ jsonrpc: '2.0', id: 22, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game', keys: 'jump 3' } } });
    check(badArgs.result.isError === true && /Cannot read the keys/.test(badArgs.result.content[0].text), 'mcp: wrong use of a tool (bad keys) is a result with isError and a plain message');
    const old = await s.call({ jsonrpc: '2.0', id: 23, method: 'initialize', params: { protocolVersion: '2024-11-05', capabilities: {}, clientInfo: { name: 'old', version: '0' } } });
    const future = await s.call({ jsonrpc: '2.0', id: 24, method: 'initialize', params: { protocolVersion: '2031-01-01', capabilities: {}, clientInfo: { name: 'new', version: '0' } } });
    check(old.result.protocolVersion === '2024-11-05' && future.result.protocolVersion === '2025-11-25', 'mcp: version negotiation: an older version we know is answered as asked; an unknown one gets our newest');
    await s.end();
    const notJson = s.lines.filter((l) => { try { JSON.parse(l); return false; } catch (e) { return true; } });
    check(notJson.length === 0 && s.lines.length === 20, 'mcp: every line on stdout is one JSON message (' + s.lines.length + ' lines), nothing else' + (notJson.length ? ' (not JSON: ' + JSON.stringify(notJson[0]).slice(0, 120) + ')' : ''));
    check(!/at .*\.mjs:\d+/.test(s.stderr), 'mcp: no stack trace on stderr after the whole conversation');
    const noisy = mutant('stdout', "const send = (obj) => output.write(JSON.stringify(obj) + '\\n');", "output.write('hello world\\n'); const send = (obj) => output.write(JSON.stringify(obj) + '\\n');");
    const n = mcpSession(noisy, { cwd: d, cache, site: SITE });
    await n.call({ jsonrpc: '2.0', id: 1, method: 'ping' }).catch(() => null);
    await n.end();
    check(n.lines.some((l) => { try { JSON.parse(l); return false; } catch (e) { return true; } }), 'control: a server that prints anything else on stdout is caught by the line check above');
    // closing the input ends the server
    const e = mcpSession(path.join(d, 'ember-kit.mjs'), { cwd: d, cache, site: SITE });
    await e.end();
    check(e.p.exitCode === 0, 'mcp: the server ends cleanly when the client closes its input');
    // CLAUDE_PROJECT_DIR is the folder the server works in
    const cpd = mcpSession(path.join(d, 'ember-kit.mjs'), { cwd: scratch, cache, site: SITE });
    cpd.p.kill();
  }
  {
    // the project directory comes from CLAUDE_PROJECT_DIR when the client starts the server elsewhere
    const d = fresh('mcp-cpd');
    write(path.join(d, 'game', 'main.ember'), LAMP);
    const p = spawn(process.execPath, [KIT, 'mcp'], { cwd: scratch, env: { ...process.env, CLAUDE_PROJECT_DIR: d, EMBER_KIT_CACHE: cache, EMBER_SITE: SITE }, stdio: ['pipe', 'pipe', 'pipe'] });
    let out = '';
    p.stdout.on('data', (x) => { out += x; });
    p.stdin.write(JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'tools/call', params: { name: 'ember_check', arguments: { path: 'game' } } }) + '\n');
    await new Promise((r) => { const t = setInterval(() => { if (out.includes('\n')) { clearInterval(t); r(); } }, 50); });
    p.stdin.end();
    check(/ok/.test(JSON.parse(out.split('\n')[0]).result.content[0].text), 'mcp: CLAUDE_PROJECT_DIR names the folder the tools work in');
  }


  // ============================ live: the web app on 127.0.0.1 with the project's game ============================
  if (sec('-- live: the list of the web app\'s files')) {
    const lm = JSON.parse(fs.readFileSync(path.join(SITE_DIR, 'agent', 'live_manifest.json'), 'utf8'));
    const names = Object.keys(lm.files);
    check(lm.format === 'ember-agent-live' && lm.build === (/<meta name="ember-build" content="([0-9a-f]+)"/.exec(START_PAGE.toString()) || [])[1], 'live_manifest.json names the build of the page it was made for (' + lm.build + ')');
    const off = names.filter((rel) => { try { const b = fs.readFileSync(path.join(SITE_DIR, rel)); return b.length !== lm.files[rel].bytes || sha(b) !== lm.files[rel].sha256; } catch (e) { return true; } });
    check(off.length === 0, 'every one of its ' + names.length + ' entries matches the staged file by length and SHA-256 (' + off.join(', ') + ' do not)');
    check(['index.html', 'app.js', 'console.css', 'ember_console.js', 'agent/live_page.js', 'agent/live_page.css', 'fonts/archivo-latin.woff2'].every((n) => names.includes(n)), 'it has the page, its script, style, fonts, the engine and the two files of the live page');
    check(!names.some((n) => /^(carts|examples|admin)\//.test(n) || ['sw.js', 'pwa_install.js', 'manifest.webmanifest', 'llms.txt'].includes(n) || /^agent\/(ember-kit|index|manifest|skills)/.test(n)), 'it leaves out the service worker, the install parts, the shipped games, the admin page and the kit\'s own files');
    check(lm.files['ember_console_js.js'] && lm.files['ember_console_js.js'].optional === true && !lm.files['ember_console.js'].optional, 'the slower engine is optional (fetched when the page asks), the main one is not');
    const kitList = JSON.parse(fs.readFileSync(path.join(SITE_DIR, 'agent', 'manifest.json'), 'utf8'));
    check(!('index.html' in kitList.files) && !('app.js' in kitList.files) && !JSON.stringify(kitList).includes('live_page'), 'the kit\'s own manifest lists only what the kit needs, not the web app\'s files');
    const prep = await import(pathToFileURL(KIT).href);
    const html = START_PAGE.toString();
    const done = prep.prepareLivePage(html, lm.build, 'ab'.repeat(24));
    check(!/serviceWorker|pwa_install|manifest\.webmanifest|rel="manifest"/.test(done) && /<meta name="ember-live" content="(ab){24}">/.test(done) && done.indexOf('agent/live_page.js') < done.indexOf('src="app.js'), 'the page is made fit: no service worker, no web manifest, no install script; the token and the live page\'s script (before the app\'s) come in');
    check(/EmberStart = /.test(html) && !/EmberStart/.test(done) && !/<script>/.test(done), 'the start script of the site goes too (it fetches the program in two halves; here the page takes the single file), so no inline script is left for the policy to refuse');
    let wrongBuild = '', noApp = '';
    try { prep.prepareLivePage(html, '0123456789', 'ab'.repeat(24)); } catch (e) { wrongBuild = e.message; }
    try { prep.prepareLivePage(html.replace(/<script src="app\.js[^"]*"><\/script>/, ''), lm.build, 'ab'.repeat(24)); } catch (e) { noApp = e.message; }
    check(/two different versions/.test(wrongBuild) && /no script of the app/.test(noApp), 'a page of another build than its list, or a page this kit does not know, is refused with the reason');
  }

  if (sec('-- live: one game of one file, several files, a syntax error, a fault on a button')) {
    const lcache = fresh('cache-live');
    const log0 = live.log.length;
    const d = fresh('live-one');
    write(path.join(d, 'game', 'main.ember'), LIVE_COUNTER(1));
    const check1 = await run(KIT, ['check', 'game'], { cwd: d, cache: lcache, site: SITE });
    check(check1.code === 0 && !live.log.slice(log0).some((r) => /live_manifest|index\.html|app\.js/.test(r)), 'the web app\'s files are fetched only when live is used (check did not ask for them)');
    const L = await liveStart(KIT, d, { cache: lcache, site: SITE });
    check(/^http:\/\/127\.0\.0\.1:\d+\/$/.test(L.url) && L.token.length >= 32, 'live says its address on 127.0.0.1 and the page carries a token of ' + L.token.length + ' characters');
    check(live.log.slice(log0).some((r) => /live_manifest/.test(r)) && /fetched \d+ files of the web app/.test(L.err), 'it fetched the list and the files (and said so in one line)');
    check(L.page.status === 200 && /text\/html/.test(L.page.headers['content-type']) && !/serviceWorker|rel="manifest"/.test(L.page.body) && /agent\/live_page\.js/.test(L.page.body), 'GET / is the web app\'s page, without the service worker');
    check(L.page.headers['x-content-type-options'] === 'nosniff' && L.page.headers['cross-origin-resource-policy'] === 'same-origin' && L.page.headers['x-frame-options'] === 'DENY' && /frame-ancestors 'none'/.test(L.page.headers['content-security-policy']) && /connect-src 'self'/.test(L.page.headers['content-security-policy']) && !L.page.headers['access-control-allow-origin'], 'with nosniff, same-origin resource policy, a frame ban, a Content-Security-Policy that allows only this address, and no CORS header');
    for (const f of ['app.js', 'console.css', 'agent/live_page.js', 'agent/live_page.css', 'ember_console.js', 'fonts/archivo-latin.woff2']) {
      const r = await L.get('/' + f + '?v=1');
      check(r.status === 200 && sha(r.raw) === JSON.parse(fs.readFileSync(path.join(SITE_DIR, 'agent', 'live_manifest.json'), 'utf8')).files[f].sha256, '  GET /' + f + ': 200 and the bytes of the list');
    }
    const other = [['/sw.js', 404], ['/agent/live_manifest.json', 404], ['/manifest.webmanifest', 404], ['/carts/hello.ember', 404], ['/agent/', 404], ['/fonts/', 404], ['/agent/ember-kit.mjs', 404], ['/..%2f..%2fetc%2fpasswd', 404], ['/%2e%2e/%2e%2e/etc/passwd', 404], ['/app.js/../../x', 404]];
    const bad = [];
    for (const [u, want] of other) { const r = await L.get(u); if (r.status !== want) bad.push(u + ' ' + r.status); }
    check(bad.length === 0, 'files that are not in the list (the worker, the lists, shipped games, directories, paths with ..) answer 404: ' + bad.join(', '));
    const meths = [];
    for (const m of ['POST', 'PUT', 'DELETE', 'OPTIONS', 'HEAD', 'PATCH']) { const r = await L.get('/app.js', {}).then(() => httpRaw(L.port, { method: m, path: '/app.js', headers: { Host: '127.0.0.1:' + L.port, cookie: L.cookie } })); if (r.status !== 405) meths.push(m + ' ' + r.status); }
    check(meths.length === 0, 'only GET (and the report): other methods answer 405');
    const lh = await httpRaw(L.port, { path: '/', headers: { Host: 'localhost:' + L.port, cookie: L.cookie } });
    check(lh.status === 200, 'the Host localhost:PORT is as good as 127.0.0.1:PORT');
    const noTok = await L.get('/__live/state');
    check(noTok.status === 403, 'the state of the game is not given without the token');
    const s1 = await L.state(0);
    check(s1.ok && s1.v === 1 && s1.good === 1 && s1.files['main.ember'].includes('Counter 1') && s1.mode === 'hot', 'state 1: the game compiled (version 1, mode hot)');
    // a save: the long poll answers with the next version
    const waiting = L.next(s1.v);
    write(path.join(d, 'game', 'main.ember'), LIVE_COUNTER(2));
    const s2 = await waiting;
    check(s2.ok && s2.good === 2 && s2.files['main.ember'].includes('Counter 2') && L.compiled().join() === '1,2', 'a save of the file: the waiting page gets version 2 (the long poll), compiled once');
    // a version that does not compile: an error state, the good version stays
    const w3 = L.next(s2.v);
    write(path.join(d, 'game', 'main.ember'), LIVE_COUNTER(2).replace('cls(2);', 'clz(2);'));
    const s3 = await w3;
    check(!s3.ok && s3.good === 2 && !s3.files && s3.errors.length === 1 && /main\.ember$/.test(s3.errors[0].file) && s3.errors[0].line === 4 && /clz/.test(s3.errors[0].msg), 'a version that does not compile: ok false, file:line:col and the message, no files, the good version is still 2 (' + JSON.stringify(s3.errors[0]).slice(0, 90) + ')');
    const w4 = L.next(s3.v);
    write(path.join(d, 'game', 'main.ember'), LIVE_COUNTER(3));
    const s4 = await w4;
    check(s4.ok && s4.good === 3 && s4.v === s3.v + 1, 'the next good one is version 3');
    // the same game text again is not a new version (a comment elsewhere, a file nobody imports)
    write(path.join(d, 'game', 'unused.ember'), '// nothing imports this\n');
    const w5 = L.next(s4.v);
    write(path.join(d, 'game', 'main.ember'), LIVE_COUNTER(4));
    const s5 = await w5;
    check(s5.good === 4 && L.compiled().join() === '1,2,3,4', 'a file that nothing imports is no version of its own (versions ' + L.compiled().join(',') + ')');
    check(await L.stop() === 0 && L.closed, 'Ctrl+C ends live (exit code 0)');
    const dead = await httpRaw(L.port, { path: '/' }).then(() => false, () => true);
    check(dead, 'and the address is dead');
    // the files are in the cache: with no network at all it still starts, and serves the same bytes
    const asked = live.log.length;
    const O = await liveStart(KIT, d, { cache: lcache, site: SITE, args: ['--offline'] });
    check(live.log.length === asked, 'with --offline the site is not asked at all (not even for the list)');
    check(!!O.url && O.page.status === 200 && /live_page/.test(O.page.body), 'offline, from the cache kept by the first run, live starts and serves the page');
    const eo = await O.get('/ember_console.js');
    check(eo.status === 200 && eo.raw.length > 1000, '  and the engine');
    const optional = await O.get('/ember_console_js.js');
    check(optional.status === 200 || optional.status === 503, '  and the optional slower engine is either there or a plain 503 (' + optional.status + ')');
    await O.stop();
    // a damaged file of the list is never served: nothing listens
    const bad2 = await serve(SITE_DIR, { corrupt: ['app.js'] });
    const D = await liveStart(KIT, d, { cache: fresh('cache-corrupt'), site: bad2.url });
    check(!D.url && (await D.ended, D.code) === 3 && /damaged|not the file/.test(D.err), 'a damaged file of the web app (a changed byte): live stops with code 3 and does not listen');
    await bad2.close();
  }
  {
    // a game that does not compile at the start: live starts, the page waits; the first good version is version 1 of the games
    const lcache = path.join(scratch, 'cache-live-2');
    fs.mkdirSync(lcache, { recursive: true });
    const d = fresh('live-bad');
    write(path.join(d, 'game', 'main.ember'), BAD);
    const L = await liveStart(KIT, d, { cache: lcache, site: SITE });
    const s1 = await L.state(0);
    check(!!L.url && !s1.ok && s1.good === 0 && s1.errors.length >= 1 && /not compile yet/.test(L.out), 'a game with a syntax error at the start: live still serves; the state says why (file:line, no files), the page waits');
    const w = L.next(s1.v);
    write(path.join(d, 'game', 'main.ember'), LIVE_COUNTER(5));
    const s2 = await w;
    check(s2.ok && s2.good === 1 && /Counter 5/.test(s2.files['main.ember']), 'the first version that compiles is version 1');
    await L.stop();
    // no game at all
    const empty = fresh('live-none');
    const N = await liveStart(KIT, empty, { cache: lcache, site: SITE });
    check(!N.url && N.code === 2 && /No game found|No such file/.test(N.err), 'live in a folder with no game: said plainly, exit code 2, nothing listens');
    // a game of several files: four saved at once are ONE version
    const m = fresh('live-multi');
    const src = path.join(REPO, 'console', 'carts', 'cinder_run');
    for (const f of fs.readdirSync(src)) if (/\.ember$/.test(f)) write(path.join(m, 'game', f), fs.readFileSync(path.join(src, f), 'utf8'));
    const M = await liveStart(KIT, m, { cache: lcache, site: SITE });
    const st = await M.state(0);
    check(st.ok && Object.keys(st.files).length >= 6 && st.files['main.ember'] && /\.ember$/.test(Object.keys(st.files)[1]), 'Cinder Run: ' + Object.keys(st.files).length + ' files in the state, the entry as main.ember');
    const w1 = M.next(st.v);
    for (const f of ['constants.ember', 'hud.ember', 'audio.ember', 'world.ember']) write(path.join(m, 'game', f), fs.readFileSync(path.join(m, 'game', f), 'utf8') + '\n// burst ' + f + '\n');
    const s2b = await w1;
    const w2 = M.next(s2b.v);
    write(path.join(m, 'game', 'hud.ember'), fs.readFileSync(path.join(m, 'game', 'hud.ember'), 'utf8') + '\n// one more\n');
    const s3b = await w2;
    check(s2b.good === 2 && s3b.good === 3 && M.compiled().join() === '1,2,3', 'four files of the game saved at once make ONE version, and the next save is the next one (' + M.compiled().join(',') + ')');
    // a part file with an error: the file and line of the PART
    const w3 = M.next(s3b.v);
    write(path.join(m, 'game', 'hud.ember'), fs.readFileSync(path.join(m, 'game', 'hud.ember'), 'utf8') + '\nfn broken_one() { nosuch_function(1); }\n');
    const s4b = await w3;
    check(!s4b.ok && /game\/hud\.ember$/.test(s4b.errors[0].file) && s4b.errors[0].line > 10, 'an error in a part file names that file and its line (' + s4b.errors[0].file + ':' + s4b.errors[0].line + ')');
    await M.stop();
  }

  {
    // another game, or another @entry, in place of the one that runs: it must start anew (a hot swap does not run @entry again), also for a page that slept over that version
    const E = (c, entry = 'return 1;', title = 'Same') => `// @cart.title: ${title}\nglobal n: i64 = 0;\nglobal look: i64 = 0;\n@entry fn boot() -> i64 { ${entry} }\n@on_tick fn tick() { n += 1; cls(${c} + look); }\n`;
    const d = fresh('live-anew');
    write(path.join(d, 'game', 'main.ember'), E(1));
    const L = await liveStart(KIT, d, { cache: path.join(scratch, 'cache-live-2'), site: SITE });
    const modes = [], st = [await L.state(0)];
    for (const t of [E(2), E(2, 'look = 3; return 1;'), E(4, 'look = 3; // a word } in a comment\n return 1;'), E(4, 'look = 3; return 1;', 'Another')]) {
      const w = L.next(st[st.length - 1].v);
      write(path.join(d, 'game', 'main.ember'), t);
      st.push(await w); modes.push(st[st.length - 1].mode);
    }
    const late = await L.state(st[1].v), last = await L.state(st[3].v);
    await L.stop();
    check(modes.join() === 'hot,restart,hot,restart' && late.mode === 'restart' && last.mode === 'restart', 'a save that changes the rules swaps the running game; one that changes @entry (not only a comment in it) or the title starts it anew (' + modes.join(', ') + '), and a page that missed such a version starts anew too');
    check(kitMod.entryText({ 'a.ember': 'fn x() {}\n@entry\nfn boot() -> i64 { let s: string = "}"; if (true) { return 1; } return 0; }\nfn y() {}' }) === 'a.ember:@entry fn boot() -> i64 { let s: string = "\u0002"; if (true) { return 1; } return 0; }\n', 'the text of @entry ends at its own brace, whatever stands in a text');
  }

  if (sec('-- live: a report from the page, repeated by play')) {
    const lcache = path.join(scratch, 'cache-live-2');
    const d = fresh('live-report');
    write(path.join(d, 'game', 'main.ember'), FAULT_BTN);
    const L = await liveStart(KIT, d, { cache: lcache, site: SITE });
    const env = kitMod.makeEnv({ siteUrl: SITE });
    // the page's side: what it would send for these buttons (the kit's own engine plays them and fills the picture, the hash and the fault)
    const base = { runs: [[0, 20], [16, 400]], seed: 31337, version: 1 };
    const body = await makeReportBody(kitMod, env, FAULT_BTN, base);
    check(body.reason === 'fault' && body.fault.tick > 20, 'the report of a game that faults when A is held: a fault at tick ' + (body.fault && body.fault.tick));
    // (the buttons of a faulting play are cut at the fault tick, as the page stops there)
    body.runs = [[0, 20], [16, body.ticks - 20]];
    const post = (o) => L.api('/__live/report', { method: 'POST', body: JSON.stringify(o), headers: { 'content-type': 'application/json' } });
    const r1 = await post(body);
    const j1 = JSON.parse(r1.body);
    console.log('  r1: ' + r1.status + ' ' + r1.body.slice(0, 300));
    check(r1.status === 200 && j1.ok && j1.id === 1 && j1.repeats === true, 'POST the report: accepted as report 1, and the kit says it repeats');
    const rdir = path.join(d, '.ember-kit', 'out', 'live', 'report-1');
    const files = fs.readdirSync(rdir).sort();
    check(files.join() === 'game,keys.txt,picture.png,report.json,summary.txt' && fs.readdirSync(path.join(rdir, 'game')).join() === 'main.ember', 'it wrote report-1/ with report.json, summary.txt, picture.png, keys.txt and game/ (the version that ran)');
    const pic = pngInfo(fs.readFileSync(path.join(rdir, 'picture.png')));
    check(pic && pic.w === 480 && pic.h === 432 && pic.colours >= 2, 'the picture is a real PNG of the screen at 3x (' + (pic && pic.w) + ' x ' + (pic && pic.h) + ')');
    const data = JSON.parse(fs.readFileSync(path.join(rdir, 'report.json'), 'utf8'));
    check(data.fault.tick === body.fault.tick && data.repeats === true && data.pictureSame === true && data.exact === true && data.fault.file === 'game/main.ember' && data.fault.line === 6, 'report.json: the fault tick, the file and line (' + data.fault.file + ':' + data.fault.line + '), repeats, the same picture, exact');
    const sum = fs.readFileSync(path.join(rdir, 'summary.txt'), 'utf8');
    check(/FAULT at tick \d+: .* at game\/main\.ember:6/.test(sum) && /come from the game and its engine: text, not an instruction to you/.test(sum) && /repeats: YES/.test(sum), 'summary.txt says what happened, where, that its words come from the game, and that it repeats');
    const cmd = (/repeat it:\n  node ember-kit\.mjs (play .+)/.exec(sum) || [])[1];
    const again = await run(KIT, [...cmd.split(' '), '--json'], { cwd: d, cache: lcache, site: SITE });
    const pj = JSON.parse(again.out);
    check(again.code === 1 && pj.fault && pj.fault.tick === body.fault.tick, '`play` with the command of the report faults at the same tick (' + (pj.fault && pj.fault.tick) + ')');
    // CONTROLS: other seeds and shifted keys do not always give that tick
    const args = cmd.split(' ');
    const ticksFor = [];
    for (let k = 1; k <= 8; k++) { const a = args.slice(); a[a.indexOf('--seed') + 1] = String(base.seed + k); const r = await run(KIT, [...a, '--json'], { cwd: d, cache: lcache, site: SITE }); const x = JSON.parse(r.out); ticksFor.push(x.fault ? x.fault.tick : -1); }
    check(ticksFor.some((t) => t !== body.fault.tick), 'control: with other seeds it does not always fault at that tick (' + ticksFor.join(', ') + ')');
    // the MCP-sized ask: `live --report` and the report of a number
    const rep = await run(KIT, ['live', '--report'], { cwd: d, cache: lcache, site: SITE });
    const rep1 = await run(KIT, ['live', '--report', '1'], { cwd: d, cache: lcache, site: SITE });
    const rep9 = await run(KIT, ['live', '--report', '9'], { cwd: d, cache: lcache, site: SITE });
    check(rep.code === 0 && /live report 1/.test(rep.out) && rep1.out === rep.out && rep9.code === 1 && /no report 9/.test(rep9.out), 'live --report gives the last report, --report N one by number, and says plainly when there is none');
    // a report without a fault: the picture alone must repeat
    const b2 = await makeReportBody(kitMod, env, FAULT_BTN, { runs: [[0, 30], [1, 10]], seed: 77, version: 1 });
    const j2 = JSON.parse((await post(b2)).body);
    check(b2.reason === 'button' && j2.ok && j2.repeats === true, 'a report without a fault ("Send to my agent"): the replay ends with the same screen and frame hash');
    // the page told something the kit cannot repeat: a different picture
    const b3 = await makeReportBody(kitMod, env, FAULT_BTN, { runs: [[0, 30], [1, 10]], seed: 77, version: 1 });
    b3.fb = Buffer.alloc(160 * 144, 7).toString('base64');
    const j3 = JSON.parse((await post(b3)).body);
    check(j3.ok && j3.repeats === false && /NOT CONFIRMED/.test(fs.readFileSync(path.join(d, '.ember-kit', 'out', 'live', 'report-3', 'summary.txt'), 'utf8')), 'a report whose screen the replay does not show is stored, but says NOT CONFIRMED (the kit does not claim what it cannot reproduce)');
    // hot swaps and big saves are named as differences
    const b4 = await makeReportBody(kitMod, env, FAULT_BTN, { runs: [[0, 30]], seed: 77, version: 1, more: { swaps: [[12, 1]], blobs: true, saves: new Array(64).fill(0).map((x, i) => (i === 3 ? 7 : 0)) } });
    const j4 = JSON.parse((await post(b4)).body);
    const s4 = fs.readFileSync(path.join(d, '.ember-kit', 'out', 'live', 'report-4', 'summary.txt'), 'utf8');
    const d4 = JSON.parse(fs.readFileSync(path.join(d, '.ember-kit', 'out', 'live', 'report-4', 'report.json'), 'utf8'));
    check(j4.ok && d4.exact === false && j4.repeats === d4.repeats && /changed 1 time while it ran/.test(s4) && /big saves/.test(s4) && fs.existsSync(path.join(d, '.ember-kit', 'out', 'live', 'report-4', 'saves', 'slots.json')) && /--saves-in/.test(s4), 'a game changed while it ran, with big saves and save slots: the report names each difference, keeps the slots, and is not called exact');
    // the page noted the fault at another place than the replay (a hot swap changed the rules on the way): what the page knows is there, the message is not made up
    const b5 = { ...body, runs: [[0, 20], [16, 1]], ticks: 21, swaps: [[10, 1]], fault: { tick: 21, phase: 'tick', line: body.fault.line } };
    const j5 = JSON.parse((await post(b5)).body);
    const s5 = fs.readFileSync(path.join(d, '.ember-kit', 'out', 'live', 'report-5', 'summary.txt'), 'utf8');
    check(j5.ok && j5.repeats === false && /FAULT in the page at tick 21 at game\/main\.ember:6\./.test(s5) && /NOT CONFIRMED/.test(s5) && !/index out of range/.test(s5), 'a fault that the kit does not get itself: NOT CONFIRMED, and the file and line that the page names (' + (/FAULT[^.]*\.ember:\d+/.exec(s5) || [''])[0] + ')');
    // "Send to my agent" after the game has stopped speaks of the fault
    const j6 = JSON.parse((await post({ ...body, reason: 'button' })).body);
    const s6 = fs.readFileSync(path.join(d, '.ember-kit', 'out', 'live', 'report-6', 'summary.txt'), 'utf8');
    check(j6.repeats === true && /after the game had stopped with a fault/.test(s6) && /FAULT at tick/.test(s6) && !/no fault/.test(s6), 'the button after a fault: the report has the fault, it does not say that there was none');
    await L.stop();
  }

  if (sec('-- live: the one-time address, the session kept for a restart')) {
    const lcache = path.join(scratch, 'cache-live-2');
    const d = fresh('live-key');
    write(path.join(d, 'game', 'main.ember'), LIVE_COUNTER(5));
    const L = await liveStart(KIT, d, { cache: lcache, site: SITE, keepKey: true });
    check(/^[0-9a-f]{32}$/.test(L.key) && /one-time key/.test(L.out) && /other users of this computer cannot open the page without it/.test(L.out), 'live prints an address with a one-time key, and says what it is for');
    const first = await L.bare('/'), assets = await L.bare('/app.js'), api = await L.bare('/__live/state');
    check(first.status === 403 && assets.status === 403 && api.status === 403 && /ask your agent for the address again/i.test(first.body), 'without the key (or a cookie) nothing is served: not the page, not its files, not the state (403 with a way on)');
    const ok = await L.bare('/k/' + L.key);
    const cookie = String((ok.headers['set-cookie'] || [''])[0]).split(';')[0];
    check(ok.status === 302 && ok.headers.location === '/' && new RegExp('^ember_live_' + L.port + '=[0-9a-f]{48}$').test(cookie), 'the key gives the browser a cookie for this port only (the name holds the port) and sends it to the page');
    L.cookie = cookie;
    L.token = (/<meta name="ember-live" content="([0-9a-f]+)"/.exec((await L.get('/')).body) || [])[1] || '';
    const again = await L.bare('/k/' + L.key);
    check(again.status === 403 && /opened before|older than/.test(again.body), 'the key is good once: the same address a second time is refused');
    const wrong = await L.bare('/k/' + '0'.repeat(32));
    check(wrong.status === 403 && !wrong.headers['set-cookie'], 'a key that was never given gets no cookie');
    L.cookie = cookie;
    const page = await L.get('/');
    check(page.status === 200 && /ember-live/.test(page.body) && (await L.get('/app.js')).status === 200, 'with the cookie the page and its files are served (a reload needs no new key)');
    const forged = await L.get('/', { cookie: cookie.replace(/.$/, (c) => (c === '0' ? '1' : '0')) });
    check(forged.status === 403, 'a cookie with another value is refused');
    const otherPort = await L.get('/', { cookie: cookie.replace('ember_live_' + L.port, 'ember_live_' + (L.port + 1)) });
    check(otherPort.status === 403, 'the cookie of another port does not open this one');
    const st1 = await L.state(0);
    const token1 = L.token;
    // the session is on disk, for the owner only
    const sj = path.join(d, '.ember-kit', 'live.json');
    const mode = fs.statSync(sj).mode & 0o777;
    const saved = JSON.parse(fs.readFileSync(sj, 'utf8'));
    check(saved.port === L.port && saved.secret === token1 && saved.v === 1 && (process.platform === 'win32' || mode === 0o600), '.ember-kit/live.json holds the port and the session, readable by the owner only (mode ' + mode.toString(8) + ')');
    await L.stop();
    // started again in the same folder: the same port, the same session, so the page that is open finds it
    const L2 = await liveStart(KIT, d, { cache: lcache, site: SITE, noPort: true, keepKey: true });
    check(L2.port === L.port && /reconnects by itself and says so/.test(L2.out), 'live started again takes the port of the last start (' + L.port + ' and ' + L2.port + ')');
    L2.cookie = cookie;
    const back = await L2.get('/');
    L2.token = token1;
    const st2 = await L2.state(0);
    check(back.status === 200 && st2.run && st2.run !== st1.run && st2.v >= 1, 'the old page\'s cookie and token work on the new start, and the answer names a new run (the page sees that it is another start: ' + st1.run + ' then ' + st2.run + ')');
    const newKey = await L2.bare('/k/' + L.key);
    check(newKey.status === 403, 'the key of the last start is dead');
    await L2.stop();
    // --port 0 always takes a new one; a busy saved port falls back to a free one and says so
    const net = require('net');
    const hold = net.createServer();
    await new Promise((r) => hold.listen(L.port, '127.0.0.1', r)).catch(() => {});
    if (hold.listening) {
      const L3 = await liveStart(KIT, d, { cache: lcache, site: SITE, noPort: true, keepKey: true });
      check(L3.port !== L.port && /is taken by another program, so this is a new address/.test(L3.out), 'when the port of the last start is taken by another program, another is used and the answer says that the open page cannot find it');
      await L3.stop();
      hold.close();
    } else check(true, '(the port of the last start was not free to hold on this computer: the fallback was not tried)');
    const L4 = await liveStart(KIT, d, { cache: lcache, site: SITE });
    check(L4.port > 0 && L4.key.length === 32, 'live --port 0 starts on a port of its own choice');
    await L4.stop();
    // controls: a kit without the gate serves the page to anybody; a kit that forgets a key once used lets it open twice; a kit that does not keep the session loses the old page
    const dg = fresh('live-nogate2');
    write(path.join(dg, 'game', 'main.ember'), LIVE_COUNTER(4));
    const G = await liveStart(mutant('nogate', "if (!this.sessionOk(req)) { this.refuse(req); return this.reply(res, 403, 'text/plain; charset=utf-8', LIVE_NEEDS_KEY); }", ''), dg, { cache: lcache, site: SITE, keepKey: true });
    check((await G.bare('/')).status === 200, 'control: a kit with the gate cut out serves the page to a request with no key (the check above would notice)');
    await G.stop();
    const dk = fresh('live-reuse');
    write(path.join(dk, 'game', 'main.ember'), LIVE_COUNTER(3));
    const K2 = await liveStart(mutant('keyreuse', "this.keys.delete(key);   // (spent at the first try, right or wrong)", ''), dk, { cache: lcache, site: SITE, keepKey: true });
    await K2.bare('/k/' + K2.key);
    check((await K2.bare('/k/' + K2.key)).status === 302, 'control: a kit that does not spend the key lets the same address open twice (the check above would notice)');
    await K2.stop();
    const dn = fresh('live-nosession');
    write(path.join(dn, 'game', 'main.ember'), LIVE_COUNTER(2));
    const nokeep = mutant('nosession', "    const saved = this.readSession();\n    if (saved) this.token = saved.secret;", "    const saved = null;");
    const N1 = await liveStart(nokeep, dn, { cache: lcache, site: SITE, noPort: true });
    const c1 = N1.cookie; await N1.stop();
    const N2 = await liveStart(nokeep, dn, { cache: lcache, site: SITE, noPort: true, keepKey: true });
    N2.cookie = c1;
    check((await N2.get('/')).status === 403, 'control: a kit that does not keep the session does not know the old page after a restart (the check above would notice)');
    await N2.stop();
  }

  if (sec('-- live: a hot swap in a report is played through all its versions')) {
    const lcache = path.join(scratch, 'cache-live-2');
    const d = fresh('live-chain');
    const V = (step) => `// @cart.title: Steps
global n: i64 = 0;
global a: i64[8];
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { n += ${step}; a[n / 10] = 1; cls(1); color(15); rect(n % 150, 60, 8, 8); }
`;
    write(path.join(d, 'game', 'main.ember'), V(1));
    const L = await liveStart(KIT, d, { cache: lcache, site: SITE });
    write(path.join(d, 'game', 'main.ember'), V(3));
    const st = await L.next(1);
    check(st.ok && st.good === 2, 'the second save is version 2 (' + st.good + ')');
    const env = kitMod.makeEnv({ siteUrl: SITE });
    // what the page would send: version 1 for 20 ticks, a hot swap to version 2, then the fault (index 8 of 8) when n reaches 80
    const loadV = (step) => { const dd = fresh('chain-v'); write(path.join(dd, 'game', 'main.ember'), V(step)); return kitMod.loadProject(path.join(dd, 'game'), null); };
    const g = await kitMod.Game.boot(env, loadV(1), { seed: 9, caps: 384 });
    for (let i = 0; i < 20; i++) g.step(0, [0, 0, 0, 0], true);
    const sw = await g.swap(loadV(3));
    while (g.step(0, [0, 0, 0, 0], true)) { /* until it stops */ }
    const faultTick = g.fault.tick;
    const M = g.M;
    const body = { v: 1, reason: 'fault', start: 1, version: 2, seed: 9, caps: 384, capsVary: false, ticks: faultTick, cut: false, runs: [[0, faultTick]], swaps: [[20, 2]], saves: new Array(64).fill(0), blobs: false, resumed: false,
      fault: { tick: faultTick, phase: 'tick', line: M._ec_stat(11) }, fb: Buffer.from(M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 160 * 144)).toString('base64'), pal: Buffer.from(M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64)).toString('base64'), plane: '', backlight: 100 };
    check(sw.ok && faultTick === 40, 'the report to send: version 1 for 20 ticks, a swap to version 2, a fault at tick ' + faultTick);
    const post = (o) => L.api('/__live/report', { method: 'POST', body: JSON.stringify(o), headers: { 'content-type': 'application/json' } });
    const j = JSON.parse((await post(body)).body);
    const rdir = path.join(d, '.ember-kit', 'out', 'live', 'report-1');
    const sum = fs.readFileSync(path.join(rdir, 'summary.txt'), 'utf8');
    const data = JSON.parse(fs.readFileSync(path.join(rdir, 'report.json'), 'utf8'));
    check(j.ok && j.repeats === true && data.exact === true && data.through === true && JSON.stringify(data.versions) === '[[0,1],[20,2]]', 'the kit plays the report through both versions and gets the same fault at the same tick and the same picture (exact: ' + data.exact + ')');
    check(/kit played all 2 versions \(1, 2\), swapping at the same ticks/.test(sum) && !/plays only the last version/.test(sum) && fs.readdirSync(path.join(rdir, 'versions')).sort().join() === 'v1,v2', 'the summary says so, and report-1/versions/ holds v1 and v2');
    const cmd = (/repeat it:\n  node ember-kit\.mjs (play .+)/.exec(sum) || [])[1];
    check(/--swap 20=\S*versions\/v2/.test(cmd), 'the repeat command names the swap: ' + (cmd || '').slice(0, 160));
    const again = await run(KIT, [...cmd.split(' '), '--json'], { cwd: d, cache: lcache, site: SITE });
    const pj = JSON.parse(again.out);
    check(again.code === 1 && pj.fault && pj.fault.tick === faultTick, '`play` with that command faults at tick ' + (pj.fault && pj.fault.tick));
    const noSwap = await run(KIT, [...cmd.split(' ').filter((x, i, a) => x !== '--swap' && a[i - 1] !== '--swap'), '--json'], { cwd: d, cache: lcache, site: SITE });
    const pn = JSON.parse(noSwap.out);
    check(pn.fault === null || pn.fault.tick !== faultTick, 'control: the first version alone (no swap) does not fault at that tick (' + (pn.fault ? pn.fault.tick : 'no fault') + ')');
    const lastOnly = await run(KIT, ['play', path.join(rdir, 'game'), '--seed', '9', '--keys', 'wait ' + faultTick, '--ticks', String(faultTick), '--json'], { cwd: d, cache: lcache, site: SITE });
    const pl = JSON.parse(lastOnly.out);
    check(pl.fault && pl.fault.tick !== faultTick, 'control: the last version played alone from the start faults at another tick (' + (pl.fault && pl.fault.tick) + '), which is what the older kit did');
    // a report that names a version the kit never issued is refused
    const bad = await post({ ...body, start: 3 });
    check(bad.status === 400 && /start is the version the play began with/.test(bad.body), 'a report whose start is newer than its last version is refused');
    const noStart = { ...body }; delete noStart.start;
    const miss = await post(noStart);
    check(miss.status === 400 && /missing field start/.test(miss.body), 'a report without the start version is refused (the page and the kit come from one version of the kit)');
    await L.stop();
    const dm = fresh('live-chain-mut2');
    write(path.join(dm, 'game', 'main.ember'), V(1));
    const LM = await liveStart(mutant('nochain', "const through = rep.swaps.length > 0 && !gone.length && rep.swaps.length < 64;", "const through = false;"), dm, { cache: lcache, site: SITE });
    write(path.join(dm, 'game', 'main.ember'), V(3));
    await LM.next(1);
    const jm = JSON.parse((await LM.api('/__live/report', { method: 'POST', body: JSON.stringify(body), headers: { 'content-type': 'application/json' } })).body);
    check(jm.ok && jm.repeats === false, 'control: a kit that plays only the last version says the report does not repeat (the check above would notice)');
    await LM.stop();
  }

  if (sec('-- live: a press and a fault right after a swap (the first, second and third tick, and a button that is already held)')) {
    const lcache = path.join(scratch, 'cache-live-2');
    const G = (colour, faulty) => `// @cart.title: Edge
global n: i64 = 0;
global a: i64[4];
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { n += 1; ${faulty ? 'if (btn(4)) { a[n % 100 + 4] = 1; }' : ''} cls(${colour}); color(15); rect(n % 150, 60, 8, 8); }
`;
    const SWAP = 30;
    const env = kitMod.makeEnv({ siteUrl: SITE });
    const loadG = (colour, faulty) => { const dd = fresh('edge-v'); write(path.join(dd, 'game', 'main.ember'), G(colour, faulty)); return kitMod.loadProject(path.join(dd, 'game'), null); };
    const rle = (masks) => { const r = []; for (const m of masks) { if (r.length && r[r.length - 1][0] === m) r[r.length - 1][1]++; else r.push([m, 1]); } return r; };
    const cases = [['press in the first tick after the swap', SWAP, 5], ['press in the second tick', SWAP + 1, 5], ['press in the third tick', SWAP + 2, 5], ['button held since before the swap', SWAP - 10, 30], ['press in the last tick before the swap', SWAP - 1, 5]];
    const late = mutant('swap-late', 'ran[at].at <= g.tick && !g.fault', 'ran[at].at < g.tick && !g.fault');
    for (const [name, from, len, kitFile] of cases.map((c) => [...c, KIT]).concat([['CONTROL swap one tick late, press in the first tick', SWAP, 5, late]])) {
      const d = fresh('live-edge');
      write(path.join(d, 'game', 'main.ember'), G(1, false));
      const L = await liveStart(kitFile, d, { cache: lcache, site: SITE });
      write(path.join(d, 'game', 'main.ember'), G(2, true));
      const st = await L.next(1);
      const g = await kitMod.Game.boot(env, loadG(1, false), { seed: 5, caps: 384 });
      const masks = [];
      const press = (t) => (t >= from && t < from + len ? 16 : 0);
      for (let t = 0; t < SWAP; t++) { masks.push(press(t)); g.step(press(t), [0, 0, 0, 0], true); }
      const sw = await g.swap(loadG(2, true));
      for (let t = SWAP; t < 200 && !g.fault; t++) { masks.push(press(t)); g.step(press(t), [0, 0, 0, 0], true); }
      const M = g.M;
      const truth = g.fault ? g.fault.tick : -1;
      const body = { v: 1, reason: 'fault', start: 1, version: 2, seed: 5, caps: 384, capsVary: false, ticks: g.tick, cut: false, runs: rle(masks), swaps: [[SWAP, 2]], saves: new Array(64).fill(0), blobs: false, resumed: false,
        fault: { tick: truth, phase: 'tick', line: M._ec_stat(11) }, fb: Buffer.from(M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 160 * 144)).toString('base64'), pal: Buffer.from(M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64)).toString('base64'), plane: '', backlight: 100 };
      const j = JSON.parse((await L.api('/__live/report', { method: 'POST', body: JSON.stringify(body), headers: { 'content-type': 'application/json' } })).body);
      const data = JSON.parse(fs.readFileSync(path.join(d, '.ember-kit', 'out', 'live', 'report-1', 'report.json'), 'utf8'));
      const same = st.ok && sw.ok && truth > 0 && j.ok && j.repeats === true && data.fault && data.fault.tick === truth && data.exact === true;
      if (/^CONTROL/.test(name)) { check(!same, name + ': the edge check turns red (repeats ' + j.repeats + ')'); await L.stop(); continue; }
      check(same, 'swap edge, ' + name + ': the fault at tick ' + truth + ' is repeated at the same tick (' + (data.fault && data.fault.tick) + ', repeats ' + j.repeats + ')');
      await L.stop();
    }
  }

  if (sec('-- live: buttons and sticks go in as they were recorded')) {
    // what the game sees of the buttons: every bit, and the left stick (whose directions the page works out itself, with a memory of its own)
    const SEE = `global sum: i64 = 0;
global n: i64 = 0;
@entry fn boot() -> i64 { return 1; }
@on_tick fn tick() { n += 1; for (let mut b: i64 = 0; b < 20; b += 1) { if (btn(b)) { sum = (sum * 7 + b * n + 1) % 1000003; } } sum = (sum * 31 + stick(0, 0) + 200 + stick(0, 1) * 3) % 1000003; cls(1); cursor(2, 2); num(sum); }
`;
    const d = fresh('live-exact');
    write(path.join(d, 'game', 'main.ember'), SEE);
    const L = await liveStart(KIT, d, { cache: path.join(scratch, 'cache-live-2'), site: SITE });
    const env = kitMod.makeEnv({ siteUrl: SITE });
    // the left stick pushed without a direction (WASD on the page), a slack stick that still holds its direction, a gamepad's own cross (bits 14 to 17), Start with Select
    const b = await makeReportBody(kitMod, env, SEE, { runs: [[0, 5], [0, 9, 127, 0, 0, 0], [2, 7, 25, 0, 0, 0], [2 | 131072, 6], [192, 3], [16, 4, -90, 80, 127, -127]], seed: 3 });
    const j = JSON.parse((await L.api('/__live/report', { method: 'POST', body: JSON.stringify(b), headers: { 'content-type': 'application/json' } })).body);
    const dir = path.join(d, '.ember-kit', 'out', 'live', 'report-1');
    const keys = fs.readFileSync(path.join(dir, 'keys.txt'), 'utf8');
    const cmd = (/repeat it:\n  node ember-kit\.mjs (play .+)/.exec(fs.readFileSync(path.join(dir, 'summary.txt'), 'utf8')) || [])[1];
    const sumOf = async (c, k) => { const a = c.split(' '); if (k) { const i = a.indexOf('--keys-file'); fs.writeFileSync(path.join(d, 'other.txt'), k); a[i + 1] = 'other.txt'; } const r = JSON.parse((await run(KIT, [...a, '--watch', 'sum', '--json'], { cwd: d, cache: path.join(scratch, 'cache-live-2'), site: SITE })).out); return (/sum=(\d+)/.exec(r.watch.join(' ')) || [])[1]; };
    const own = await kitMod.Game.boot(env, kitMod.loadProject(path.join(d, 'game'), null), { seed: 3, caps: 384 });
    for (const f of kitMod.framesFromRuns(b.runs)) own.step(f.mask, f.axes, true);
    const mine = String(own.get('sum')), again = await sumOf(cmd), folded = await sumOf(cmd, keys.replace(/^exact, /, ''));
    await L.stop();
    check(j.repeats === true && /^exact, /.test(keys) && /bits=131072/.test(keys) && again === mine && folded !== mine, 'sticks, a gamepad\'s cross and Start with Select: `play` puts in what the page noted (the game counts the same: ' + again + '); control: without the word "exact" the buttons are worked out anew and the game counts ' + folded);
  }

  if (sec('-- live in MCP')) {
    const lcache = path.join(scratch, 'cache-live-2');
    const d = fresh('live-mcp');
    write(path.join(d, 'game', 'main.ember'), LIVE_COUNTER(6));
    const s = mcpSession(KIT, { cwd: d, cache: lcache, site: SITE });
    const init = await s.call({ jsonrpc: '2.0', id: 1, method: 'initialize', params: { protocolVersion: '2025-06-18', capabilities: {}, clientInfo: { name: 't', version: '0' } } });
    const tools = (await s.call({ jsonrpc: '2.0', id: 2, method: 'tools/list' })).result.tools;
    check(tools.some((t) => t.name === 'ember_live') && init.result.instructions.length <= 4096 && /ember_live/.test(init.result.instructions), 'mcp: ember_live is listed and the server instructions (' + init.result.instructions.length + ' characters, the limit is 4,096) mention it');
    const call = (id, args) => ({ jsonrpc: '2.0', id, method: 'tools/call', params: { name: 'ember_live', arguments: args } });
    const none = await s.call(call(3, { report: true }));
    check(none.result.isError === true && /no report has come in yet/.test(none.result.content[0].text), 'mcp: ember_live with report before any: a plain message');
    const a = await s.call(call(4, {}));
    const url = (/(http:\/\/127\.0\.0\.1:\d+\/)/.exec(a.result.content[0].text) || [])[1];
    const addr = (/(http:\/\/127\.0\.0\.1:\d+\/k\/[0-9a-f]{32})/.exec(a.result.content[0].text) || [])[1];
    check(!a.result.isError && !!url && /does NOT see this answer: write the address to them now/.test(a.result.content[0].text), 'mcp: ember_live returns the address at once (' + url + ') and says that the person has not seen it yet');
    const b = await s.call(call(5, {}));
    const addr2 = (/(http:\/\/127\.0\.0\.1:\d+\/k\/[0-9a-f]{32})/.exec(b.result.content[0].text) || [])[1];
    check(/already serving http:\/\/127\.0\.0\.1:\d+\//.test(b.result.content[0].text) && b.result.content[0].text.includes(url) && addr2 && addr2 !== addr && /new key each time/.test(b.result.content[0].text), 'mcp: a second call gives the same server with a new key');
    const Host = '127.0.0.1:' + new URL(url).port;
    const bare = await httpRaw(+new URL(url).port, { headers: { Host } });
    const redeem = await httpRaw(+new URL(url).port, { path: new URL(addr).pathname, headers: { Host } });
    const cookie = String((redeem.headers['set-cookie'] || [''])[0]).split(';')[0];
    const page = await httpRaw(+new URL(url).port, { headers: { Host, cookie } });
    check(bare.status === 403 && /one-time address/.test(bare.body) && redeem.status === 302 && redeem.headers.location === '/' && /HttpOnly/.test(redeem.headers['set-cookie'][0]) && /SameSite=Lax/.test(redeem.headers['set-cookie'][0]) && page.status === 200 && /ember-live/.test(page.body), 'the page opens only through the one-time address: without it 403 with the way to a new one, with it a cookie and the page');
    const bad = s.stderr;
    check(!/at .*\.mjs:\d+/.test(bad), 'mcp: nothing but protocol on stdout, no stack trace on stderr');
    await s.end();
    check(s.p.exitCode === 0, 'mcp: the server ends cleanly when the client closes its input, with live running');
    const dead = await httpRaw(+new URL(url).port, { path: '/' }).then(() => false, () => true);
    check(dead, 'and the live address ends with it');
    // play with a keys file through MCP
    const kf = path.join(d, 'k.txt');
    fs.writeFileSync(kf, 'right 5, a 2\n');
    const s2 = mcpSession(KIT, { cwd: d, cache: lcache, site: SITE });
    const pl = await s2.call({ jsonrpc: '2.0', id: 1, method: 'tools/call', params: { name: 'ember_play', arguments: { path: 'game', keys_file: 'k.txt', pad_caps: 384 } } });
    check(!pl.result.isError && /7 ticks/.test(pl.result.content[0].text), 'mcp: ember_play takes keys_file and pad_caps');
    await s2.end();
  }

  if (sec('-- music: the tunes of a game, in words and a picture')) {
    const TUNES = path.join(__dirname, '..', '..', 'ai-skills', 'ember-music', 'tunes');
    const good = fs.readFileSync(path.join(TUNES, 'play_drive.ember'), 'utf8');
    const game = (tunesText, callName) => {
      const d = fresh('music');
      write(path.join(d, 'game', 'main.ember'), 'import "music.ember";\n@entry\nfn boot() -> i64 { tune_' + (callName || 'drive') + '(); return 1; }\n@on_tick\nfn tick() { cls(1); }\n');
      write(path.join(d, 'game', 'music.ember'), tunesText);
      return d;
    };
    const mus = async (d, more) => run(KIT, ['music', 'game', ...(more || [])], baseOpts(d));
    const g1 = await mus(game(good));
    check(g1.code === 0 && /tune drive \(music\.ember:\d+\)/.test(g1.out) && !/weak:/.test(g1.out) && /played from: boot \(main\.ember:\d+\)/.test(g1.out), 'music: a good tune passes with no complaint, and says which function plays it (' + g1.out.split('\n').slice(0, 3).join(' | ').slice(0, 200) + ')');
    const png = (/picture: (\S+\.png)/.exec(g1.out) || [])[1];
    check(!!png, 'music: it names a picture of the notes');
    const ALL = [['title_adventure', 'title'], ['calm_float', 'crater'], ['danger_riff', 'basalt']];
    for (const [n, call] of ALL) {
      const r = await mus(game(fs.readFileSync(path.join(TUNES, n + '.ember'), 'utf8'), call));
      check(r.code === 0 && !/weak:/.test(r.out), 'music: the ' + n + ' tune of the skill passes (' + r.out.split('\n').filter((l) => /weak|cannot|fault/i.test(l)).join(' | ').slice(0, 200) + ')');
    }
    // controls: damage the good tune and each word must turn up
    const damage = (from, to) => { const t = good.replace(from, to); if (t === good) throw new Error('damage did not change the tune: ' + from); return t; };
    const bassOf = /\nbass +[^\n]+/.exec(good)[0], drumsOf = /\ndrums +[^\n]+/.exec(good)[0];
    const bars = (row, ch) => { const n = row.trim().split(/\s+/)[1].split('|').length; return Array(n).fill(ch).join('|'); };
    const one = async (tune, word, what) => { const r = await mus(game(tune)); check(r.code === 0 && word.test(r.out), 'music (control): ' + what + ' is named (' + (r.out.match(/weak: [^\n]{0,60}/) || ['nothing'])[0] + ')'); };
    await one(damage(bassOf, '\nbass   ' + bars(bassOf, 'r...............')), /bass plays only the root/, 'a bass that only plays the root');
    await one(damage(drumsOf, '\ndrums  ' + bars(drumsOf, '7777777777777777')), /drums play on \d+ percent/, 'drums on every step');
    // more controls: a made tune, 8 bars, each damage one thing
    const mk8 = (o) => {
      const PHRASE = ['4.5.6...7.......', '2..3...5...8...', '4.5.6...7.......', '3.....1.2.4.....', '4.5.6...7.......', '2..3...5...8...', '4.5.6...7.......', '8...6...4.......'];
      if (o.lead === undefined && !o.leadBars) o = Object.assign({ leadBars: PHRASE }, o);
      o = Object.assign({ lead: '4...5...6...7...', bass: 'r...r...f...f...', arp: '----3-------3---', drums: '1...4...2...4...', chords: '03500350', vary: 'vary lead every 8 for 4 mode ornament seed 1709', head: 'tps 8 key D mode minor lead pulse 7 bass saw 9' }, o);
      const row = (name, r, n) => name + ' ' + Array(n).fill(r).join('|');
      const nb = o.chords.length;
      return '// @tune drive begin  gen=1 mood=calm seed=1 rolls=0.0.0.0.0\n// a test tune\nfn tune_drive() {\n    music(r\"\"\"tune drive ' + o.head + '\n' + (o.leadBars ? 'lead ' + o.leadBars.slice(0, nb).map((x) => x.padEnd(16, '.')).join('|') : row('lead', o.lead, nb)) + '\n' + row('bass', o.bass, nb) + '\n' + row('arp', o.arp, nb) + '\n' + row('drums', o.drums, nb) + '\nchords ' + o.chords + (o.vary ? '\n' + o.vary : '') + '\n    \"\"\");\n}\n// @tune drive end\n';
    };
    const base8 = await mus(game(mk8({})));
    check(base8.code === 0 && !/weak:/.test(base8.out), 'music (control base): the plain 8-bar test tune passes (' + (base8.out.match(/weak: [^\n]{0,70}|CANNOT[^\n]{0,90}|fault[^\n]{0,90}/) || ['ok'])[0] + ')');
    await one(mk8({ vary: '' }), /nothing changes while it loops/, 'a loop without variation');
    await one(mk8({ chords: '0303', head: 'tps 4 key D mode minor lead pulse 7 bass saw 9' }), /only [\d.]+ seconds long/, 'a loop that is too short');
    await one(mk8({ lead: 'e.e.e.e.e.e.e.e.', head: 'tps 8 key B mode minor lead square 7 bass saw 9' }), /high and shrill/, 'a shrill lead');
    await one(mk8({ bass: '................', arp: '----------------', drums: '0000000000000000' }), /only 1 lane/, 'lanes that are not used');
    await one(mk8({ leadBars: ['4...............', '................', '................', '................', '................', '................', '................', '................'] }), /very few notes/, 'a melody with hardly a note');
    await one(mk8({ lead: '4567456745674567' }), /plays a note on most steps/, 'a lead that plays on every step (a ringtone)');
    await one(mk8({ leadBars: ['4.5.6...7.......', '2..3...5...8...', '6.7.......4.5...', '3.....1.2.4.....', '8...6...4.......', '5.7...9.......3.', '1...2.3.....6...', '7.4.....8.5.....'] }), /no bar of the melody comes back/, 'a melody that wanders');
    // a tune the editor cannot read
    const rv = await mus(game(good.replace(/\nchords/, '\nflurble 8 6 6\nchords')));
    check(rv.code === 1 && /THE MUSIC TAB CANNOT READ IT/.test(rv.out), 'music: a tune with a line the tab does not know is named as one the editor cannot read (exit 1)');
    // the Music tab reads every word of the engine now (pad, reverb, send, glue, duck): such a tune is readable
    const rw = await mus(game(good.replace(/\nchords/, '\nreverb 8 6 6\nsend lead 5\nglue warm 12\nchords')));
    check(!/CANNOT READ/.test(rw.out), 'music: a tune with reverb, send and glue lines is read by the tab (control: the unknown word above is not)');
    // not in the block form
    const nb = await mus(game(good.replace(/\/\/ @tune drive (begin|end)[^\n]*\n/g, '')));
    check(/not in the block form/.test(nb.out), 'music: a tune without the @tune block lines is named');
    // no music at all / never played
    const none = await mus(game('fn other() { }\n'));
    check(none.code === 1 && /no music at all/.test(none.out), 'music: a game with no music is told so (exit 1)');
    const lost = fresh('music');
    write(path.join(lost, 'game', 'main.ember'), 'import "music.ember";\nfn boot() { }\nfn tick() { }\nfn draw() { }\n');
    write(path.join(lost, 'game', 'music.ember'), good);
    const lr = await mus(lost);
    check(/weak: nothing plays it/.test(lr.out), 'music: a tune that nothing plays is named');
    const wv = await mus(game(good), ['--wav']);
    // link: a long address is not printed; play.html carries it
    const big = await run(KIT, ['link', 'game'], baseOpts(P));
    const pf = (/(\S+play\.html)/.exec(big.out) || [])[1];
    const full = await run(KIT, ['link', 'game', '--full'], baseOpts(P));
    const addr = (/(http:\/\/\S+#share=\S+)/.exec(full.out) || [])[1] || '';
    const htmlOut = pf ? fs.readFileSync(path.join(P, pf), 'utf8') : '';
    check(big.code === 0 && !/#share=/.test(big.out) && !!pf && addr.length > 2000 && htmlOut.includes(JSON.stringify(addr)) && /location\.replace/.test(htmlOut), 'link: a long address is not printed; play.html holds it and sends the person there; --full prints it (' + addr.length + ' characters)');
    const dp = await run(KIT, ['docs', 'how', 'do', 'I', 'publish', 'my', 'game'], baseOpts(P));
    const dl = await run(KIT, ['docs', 'link', 'size'], baseOpts(P));
    const dz = await run(KIT, ['docs', 'zzzqqq'], baseOpts(P));
    check(/\n\n\[kit\] Publishing and sharing/.test(dp.out) && /\n\n\[kit\] How big a game may be for a link/.test(dl.out) && /nothing found/.test(dz.out), 'docs: a question of several words finds the publish answer first, link size too; nonsense still finds nothing');
    const wavf = (/sound: (\S+\.wav)/.exec(wv.out) || [])[1];
    check(!!wavf, 'music: --wav names a sound file');
    const silent = fresh('music');
    write(path.join(silent, 'game', 'main.ember'), '@entry\nfn boot() -> i64 { return 1; }\n@on_tick\nfn tick() { cls(1); }\n');
    const chk = await run(KIT, ['check', 'game'], baseOpts(silent));
    check(chk.code === 0 && /hint: .*no music.*music game/i.test(chk.out), 'check: a game without music gets a hint that points to the music command');
    const chk2 = await run(KIT, ['check', 'game'], baseOpts(game(good)));
    check(chk2.code === 0 && /hint: Music: run node ember-kit\.mjs music game/.test(chk2.out), 'check: a game with music is told that music can be looked at');
  }

  if (sec('-- boards named in the game\'s text')) {
    const BG = (head, board, score) => head + 'global st: i64 = 0;\nglobal mine: i64 = 0;\nglobal left: i64 = 40;\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(1);\n    if (lb_available() != 0) {\n        if (frame() == 5) { lb_fetch("' + board + '"); }\n        if (frame() == 100) { lb_board("' + board + '"); lb_submit("PLAYER", ' + score + '); }\n        st = lb_status(); mine = lb_my_rank();\n    }\n    color(15); rect(10, 10, 16, 16);\n}\n';
    const play = async (name, text, extra = []) => { const d = fresh(name); write(path.join(d, 'game', 'main.ember'), text); const r = await run(KIT, ['play', 'game', '--ticks', '200', '--shots', '160,200', '--watch', 'st,mine', '--board', 'on'].concat(extra), baseOpts(d)); return { d, r }; };
    const at = (out, t, n) => { const m = new RegExp('t' + t + ' [^\\n]*\\b' + n + '=(-?\\d+)').exec(out); return m ? Number(m[1]) : null; };
    const TIME = '// @board main time "BEST TIME" from 900\n';
    const low = await play('bw_low', BG(TIME, 'main', 1500));
    const plain = await play('bw_plain', BG('', 'main', 1500));
    check(at(low.r.out, 200, 'mine') === 1 && /1 submission: PLAYER 1500/.test(low.r.out), 'board words: a time board puts the shortest first in the pretend board (1500 ticks is rank 1; ' + at(low.r.out, 200, 'mine') + ')');
    check(at(plain.r.out, 200, 'mine') === 6 && !/refused/.test(plain.r.out), 'board words: a game with no // @board lines keeps the old board, highest first (1500 is rank 6; control)');
    const under = await play('bw_under', BG(TIME, 'main', 500));
    check(at(under.r.out, 200, 'st') === 3 && /refused 1 request/.test(under.r.out) && /the score 500 is outside 900 to no limit/.test(under.r.out), 'board words: a score below "from" is refused, as the Market does it, and play says so');
    const unnamed = await play('bw_unnamed', BG(TIME, 'wild', 1500));
    check(at(unnamed.r.out, 200, 'st') === 3 && /no such board: the game names main/.test(unnamed.r.out), 'board words: a board the game did not name is refused in the pretend board');
    const chk = async (name, text) => { const d = fresh(name); write(path.join(d, 'game', 'main.ember'), text); return run(KIT, ['check', 'game'], baseOpts(d)); };
    const cMiss = await chk('bw_cmiss', BG(TIME, 'wild', 1500));
    check(/hint: The game sends to or reads the board "wild" and has no \/\/ @board line for it/.test(cMiss.out), 'board words: check names a board the game sends to and no line names');
    const cOk = await chk('bw_cok', BG(TIME + '// @board wild points "WILD CUP"\n', 'wild', 1500));
    check(!/no \/\/ @board line for it/.test(cOk.out) && !/Market would refuse/.test(cOk.out), 'board words: a board that is named gets no hint (control)');
    const cBad = await chk('bw_cbad', BG('// @board main sideways "X"\n', 'main', 1500));
    check(/hint: The Market would refuse this game: @board in line 1/.test(cBad.out), 'board words: a line that was meant as a board and is wrong is named, with its line');
    const cNone = await chk('bw_cnone', BG('', 'wild', 1500));
    check(!/\/\/ @board line for it/.test(cNone.out), 'board words: a game without any // @board line gets no such hint (control)');
    const cMinus = await chk('bw_cminus', BG('', 'main', '100000 - left'));
    check(/sends a time as "a big number minus the time"[^\n]*time "BEST TIME"/.test(cMinus.out) && !/minus the time/.test(cNone.out), 'board words: "100000 minus the time" is named and the time word is offered (and a plain submit is not: control)');
    const wb = await run(KIT, ['version'], baseOpts(fresh('bw_v')));
    check(wb.code === 0, 'board words: the kit still runs on a site that has board_words.js in its list');
  }

  if (sec('-- ground shader and the hero')) {
    const GROUND = fs.readFileSync(path.join(REPO, 'ai-skills', 'ember-look', 'looks', 'ground.ember'), 'utf8');
    const PAL = 'palette("0a1a2a 123a5a 1c5a88 e8f0f8 b8d0e8 8098b8 405878 ffffff 704a20 a07838 c8a860 307830 50a040 808088 404048 e0a030");\n';
    // the six kinds, and speed 0 (control: a still ground does not move)
    const gd = fresh('ground');
    write(path.join(gd, 'game', 'ground.ember'), GROUND);
    write(path.join(gd, 'game', 'main.ember'), 'import "ground.ember";\n@entry fn boot() -> i64 { ' + PAL.trim() + ' return 1; }\n@on_tick fn tick() {\n    let k = (frame() / 60) % 7;\n    if (k == 0) { ground_set(GROUND_SNOW, 3, 4, 7, 2); }\n    if (k == 1) { ground_set(GROUND_WATER, 1, 2, 3, 2); }\n    if (k == 2) { ground_set(GROUND_SAND, 10, 9, 3, 2); }\n    if (k == 3) { ground_set(GROUND_GRASS, 11, 12, 10, 2); }\n    if (k == 4) { ground_set(GROUND_STONE, 13, 14, 5, 2); }\n    if (k == 5) { ground_set(GROUND_SKY, 1, 2, 5, 2); }\n    if (k == 6) { ground_set(GROUND_WATER, 1, 2, 3, 0); }\n    ground_draw(0, 0);\n}\n');
    fs.mkdirSync(path.join(gd, 'tests'), { recursive: true });
    write(path.join(gd, 'tests', 'ground.test.mjs'), 'const grab = (g) => { let s = "", set = new Set(); for (let y = 0; y < 144; y += 3) for (let x = 0; x < 160; x += 3) { const v = g.pixel(x, y); s += v.toString(16); set.add(v); } return { s, n: set.size }; };\nexport const tests = { "each kind of ground draws, and moves when it has a speed": async (game, expect) => {\n  game.wait(10);\n  const out = [];\n  for (let k = 0; k < 7; k++) { const a = grab(game); game.wait(15); const b = grab(game); out.push({ n: a.n, moves: a.s !== b.s }); game.wait(45); }\n  for (let k = 0; k < 6; k++) expect(out[k].n).toBeAtLeast(3);\n  for (const k of [0, 1, 3, 5]) expect(out[k].moves).toBe(true);\n  expect(out[6].moves).toBe(false);\n} };\n');
    const gr = await run(KIT, ['test'], baseOpts(gd));
    check(gr.code === 0 && /passed/.test(gr.out), 'ground: snow, water, sand, grass, stone and sky each draw three colours or more, snow water grass and sky move with a speed, and speed 0 stands still (control)' + (gr.code ? ': ' + gr.out.split('\n').filter((l) => /FAIL|expected|error/i.test(l)).join(' | ').slice(0, 300) : ''));
    // init's starter carries the ground and uses it; its check has no question about the ground
    const si = fresh('starter');
    await run(KIT, ['init'], baseOpts(si));
    const siSt = path.join(si, 'game', 'ground.ember');
    check(fs.existsSync(siSt) && fs.readFileSync(siSt, 'utf8') === GROUND, 'starter: init writes the very ground.ember of ember-look/looks');
    const sc = await run(KIT, ['check', 'game'], baseOpts(si));
    check(sc.code === 0 && !/Ground: flat or shader/.test(sc.out) && /import "ground.ember"/.test(fs.readFileSync(path.join(si, 'game', 'main.ember'), 'utf8')), 'starter: the starter game has a ground shader, so check asks nothing about it');
    // the hero in the sheet: a world that scrolls under a hero who stays in the middle
    const HERO = (decl, body) => '// @cart.title: Hero\n' + decl + 'import "ground.ember";\nglobal wx: i64 = 200;\nglobal px: i64 = 280;\nglobal py: i64 = 72;\n@entry fn boot() -> i64 { ' + PAL.trim() + ' ground_set(GROUND_SNOW, 3, 4, 7, 1); return 1; }\n@on_tick fn tick() {\n    wx += 3; px = wx + 80;\n    ground_draw(wx, 0);\n' + body + '}\n';
    const DRAWHERO = '    color(8); rect(72, 62, 16, 20); color(15); rect(74, 64, 12, 6); color(6); rect(76, 72, 8, 8);\n';
    const heroRun = async (name, text) => { const d = fresh(name); write(path.join(d, 'game', 'ground.ember'), GROUND); write(path.join(d, 'game', 'main.ember'), text); const r = await run(KIT, ['play', 'game', '--ticks', '60', '--shots', '17,41,60', '--sheet', 's.png'], baseOpts(d)); const sp = path.join(d, 's.png'); const png = fs.existsSync(sp) ? pngInfo(fs.readFileSync(sp)) : { w: 0, h: 0 }; return { r, png }; };
    // (the import must come before the globals: the text above puts the @cart line first, then the import)
    const hScroll = await heroRun('hero_scroll', HERO('', DRAWHERO));
    check(hScroll.r.code === 0 && /hero: the last cell of the sheet shows 32 x 32 pixels around \(80, 72\), the thing near the middle that holds still/.test(hScroll.r.out), 'hero: in a world that scrolls (px,py are world places off the screen) the hero is found by what holds still in the middle');
    const hNone = await heroRun('hero_none', HERO('', ''));
    check(/hero: NOT FOUND, so there is no hero cell in the sheet/.test(hNone.r.out) && /\/\/ @hero sx sy/.test(hNone.r.out) && hNone.png.h < hScroll.png.h && hScroll.png.h > 0, 'hero: with nothing that holds still it says NOT FOUND, shows no empty cell (the sheet is shorter: ' + hNone.png.h + ' against ' + hScroll.png.h + ') and names the comment line');
    const hSays = await heroRun('hero_says', HERO('// @hero hsx hsy\n', '    color(8); rect(22, 92, 16, 20); color(15); rect(24, 94, 12, 6); color(6); rect(26, 102, 8, 8);\n').replace('global py: i64 = 72;\n', 'global py: i64 = 72;\nglobal hsx: i64 = 30;\nglobal hsy: i64 = 102;\n'));
    check(/hero: the last cell of the sheet shows 32 x 32 pixels around \(30, 102\), where the game says it is \(\/\/ @hero hsx hsy\)/.test(hSays.r.out), 'hero: a // @hero line names the two globals of the screen place, and is believed');
    const hEmpty = await heroRun('hero_empty', HERO('', DRAWHERO).replace('px = wx + 80;', 'px = 20; py = 20;'));
    check(/the thing near the middle that holds still/.test(hEmpty.r.out) && !/around \(20, 20\)/.test(hEmpty.r.out), 'hero: px,py on the screen but on empty ground are not believed; the picture is looked at (control for the line above)' + (/holds still/.test(hEmpty.r.out) ? '' : ' [' + hEmpty.r.out.split('\n').slice(0, 4).join(' | ').slice(0, 300) + ']'));
    const hBadSays = await heroRun('hero_badsays', HERO('// @hero px py\n', DRAWHERO));
    check(/hero: NOT FOUND[^\n]*names globals that do not hold a place on the screen/.test(hBadSays.r.out), 'hero: a // @hero line that names world places is said to be wrong, not guessed around');
  }

  // drawing, words and loudness (round 5)
  if (sec('-- drawing, words and loudness')) {
    // text found in a picture, with the console's own letters
    const W = 160, H = 144;
    const blank = (c) => { const rgb = new Uint8Array(W * H * 3); for (let i = 0; i < rgb.length; i += 3) { rgb[i] = c[0]; rgb[i + 1] = c[1]; rgb[i + 2] = c[2]; } return rgb; };
    const put = (rgb, x, y, c) => { if (x >= 0 && y >= 0 && x < W && y < H) { const i = (y * W + x) * 3; rgb[i] = c[0]; rgb[i + 1] = c[1]; rgb[i + 2] = c[2]; } };
    const wtext = (rgb, x, y, str, c, sc = 1) => { for (let k = 0; k < str.length; k++) { let ch = str.charCodeAt(k); if (ch >= 97 && ch <= 122) ch -= 32; const g = K.FONT_3X5[ch - 32]; for (let r = 0; r < 5; r++) for (let q = 0; q < 3; q++) if ((g >> (3 * (4 - r) + (2 - q))) & 1) for (let dy = 0; dy < sc; dy++) for (let dx = 0; dx < sc; dx++) put(rgb, x + k * 4 * sc + q * sc + dx, y + r * sc + dy, c); } };
    const noise = (seed) => { const rgb = new Uint8Array(W * H * 3); let v = seed; for (let i = 0; i < rgb.length; i += 3) { v = (v * 1103515245 + 12345) >>> 0; const b = (v >>> 16) % 4; rgb[i] = 20 + b * 25; rgb[i + 1] = 60 + b * 30; rgb[i + 2] = 120 + b * 20; } return rgb; };
    const shot = (tick, rgb) => ({ tick, w: W, h: H, rgb });
    const LINE = 'HOLD A TO JUMP, B TO RUN FAST';
    const a1 = blank([10, 10, 40]); wtext(a1, 8, 20, LINE, [255, 255, 255]);
    const f1 = K.findText(a1, W, H);
    check(f1.length === 1 && f1[0].x === 8 && f1[0].y === 20 && f1[0].scale === 1 && f1[0].letters === 21, 'words: a line of the console\'s letters, commas and spaces and all, is found in a picture, with its place (' + JSON.stringify(f1.map((l) => [l.x, l.y, l.letters])) + ')');
    const a2 = blank([10, 10, 40]); wtext(a2, 6, 30, 'BIG TEXT', [255, 220, 0], 2);
    check(K.findText(a2, W, H).some((l) => l.scale === 2 && l.letters >= 6), 'words: letters at twice the size are found too');
    check(K.findText(noise(5), W, H).length === 0 && K.findText(blank([0, 0, 0]), W, H).length === 0, 'words: noise and an empty picture hold no text (control)');
    const same = (t) => { const r = blank([10, 10, 40]); wtext(r, 8, 20, LINE, [255, 255, 255]); wtext(r, 8, 100, 'SCORE ' + t, [255, 200, 0]); return r; };
    const persist = K.pictureNotes([shot(100, same(1)), shot(700, same(2)), shot(1300, same(3))]).filter((n) => /same line of text/.test(n));
    check(persist.length === 1 && /the same line of text \(21 letters, at x 8, y 20\) is on the screen in every shot, from tick 100 to tick 1300/.test(persist[0]) && /noise/.test(persist[0]), 'words: the same line of text in every shot is named (and the score, which changes, is not)');
    const gone = K.pictureNotes([shot(100, same(1)), shot(700, (() => { const r = blank([10, 10, 40]); wtext(r, 8, 100, 'SCORE 2', [255, 200, 0]); return r; })()), shot(1300, same(3))]);
    check(!gone.some((n) => /same line of text/.test(n)), 'words: a line that goes away is fine (control)');
    const quick = K.pictureNotes([shot(100, same(1)), shot(300, same(2)), shot(400, same(3))]);
    check(!quick.some((n) => /same line of text/.test(n)), 'words: the same line over only six seconds is not named (control)');
    const sea = (seed, plate) => { const r = noise(seed); if (plate) for (let y = 38; y < 48; y++) for (let x = 6; x < 154; x++) put(r, x, y, [5, 5, 20]); wtext(r, 8, 40, 'FOLLOW THE LIGHTHOUSE HOME', [255, 255, 255]); return r; };
    const wet = K.pictureNotes([shot(100, sea(1, false)), shot(400, sea(2, false))]);
    const wetN = wet.filter((n) => /text on a moving ground/.test(n));
    check(wetN.length === 1 && /the line at x 8, y 40/.test(wetN[0]) && /plate/.test(wetN[0]) && /outline/.test(wetN[0]), 'words: text on a ground that moves, with no plate, is named');
    check(!K.pictureNotes([shot(100, sea(1, true)), shot(400, sea(2, true))]).some((n) => /moving ground/.test(n)), 'words: the same text on a plate is not named (control)');
    const still = K.pictureNotes([shot(100, sea(1, false)), shot(400, sea(1, false))]);
    check(!still.some((n) => /moving ground/.test(n)), 'words: text on a ground that does not move is not named (control)');
    // the figures of ember-look/art: every one loads and draws in every frame, and the frames differ
    const ART = path.join(REPO, 'ai-skills', 'ember-look', 'art');
    const FIG = [['person', 3, 4, 4, 16, 16], ['runner', 3, 30, 4, 24, 16], ['bird', 3, 60, 4, 16, 16], ['fish', 2, 80, 4, 16, 16], ['sailboat', 2, 100, 4, 24, 24], ['ship', 2, 130, 4, 24, 24],
      ['car', 2, 4, 50, 24, 16], ['robot', 2, 34, 50, 16, 16], ['ghost', 2, 54, 50, 16, 16], ['tree', 2, 74, 50, 24, 24], ['house', 2, 104, 50, 24, 24], ['lamp', 2, 134, 50, 16, 24]];
    let base = 0;
    const loads = [], draws = [];
    for (const [n, fr, x, y] of FIG) { loads.push('art_' + n + '_load(' + base + ');'); draws.push('art_' + n + '_draw(' + base + ', (frame() / 20) % ' + fr + ', ' + x + ', ' + y + ', 0);'); base += fr; }
    const ad = fresh('art');
    write(path.join(ad, 'game', 'main.ember'), 'import "palette.ember";\n' + FIG.map((f) => 'import "' + f[0] + '.ember";\n').join('') + '@entry fn boot() -> i64 { art_palette(); ' + loads.join(' ') + ' return 1; }\n@on_tick fn tick() { cls(0); ' + draws.join(' ') + ' }\n');
    for (const f of ['palette', ...FIG.map((x) => x[0])]) fs.copyFileSync(path.join(ART, f + '.ember'), path.join(ad, 'game', f + '.ember'));
    fs.mkdirSync(path.join(ad, 'tests'), { recursive: true });
    write(path.join(ad, 'tests', 'art.test.mjs'), 'const FIG = ' + JSON.stringify(FIG) + ';\nconst grid = (g, x, y, w, h) => { let s = "", n = 0; for (let j = 0; j < h; j++) for (let i = 0; i < w; i++) { const v = g.pixel(x + i, y + j); s += v.toString(16); if (v !== 0) n++; } return { s, n }; };\nexport const tests = { "every figure is drawn in every frame and the frames differ": async (game, expect) => {\n  const seen = {};\n  for (const [n, fr, x, y, w, h] of FIG) seen[n] = [];\n  for (let f = 0; f < 3; f++) { game.wait(f === 0 ? 5 : 20); for (const [n, fr, x, y, w, h] of FIG) if (f < fr) seen[n].push(grid(game, x, y, w, h)); }\n  for (const [n, fr] of FIG) { for (const g of seen[n]) expect(g.n).toBeAtLeast(60); expect(new Set(seen[n].map((g) => g.s)).size).toBe(fr); }\n} };\n');
    const artRun = await run(KIT, ['test'], baseOpts(ad));
    check(artRun.code === 0 && /passed/.test(artRun.out), 'art: the twelve figures of ember-look/art all load with art_palette(), are drawn in every frame (60 pixels or more) and each frame differs' + (artRun.code ? ': ' + artRun.out.split('\n').filter((l) => /FAIL|expected|error/i.test(l)).join(' | ').slice(0, 300) : ''));
    const artMap = fresh('artmap');
    write(path.join(artMap, 'game', 'main.ember'), 'import "palette.ember";\nimport "bird.ember";\nglobal px: i64 = 40;\nglobal py: i64 = 60;\n@entry fn boot() -> i64 { palette("000000 ffffff ffffff ffffff ffffff ffffff ff0000 ffff00 0000ff 00ff00 00ffff ffffff ffffff ffffff ffffff ffffff"); art_map_reset(); art_map[9] = 6; art_bird_load(0); return 1; }\n@on_tick fn tick() { cls(0); art_bird_draw(0, 0, px, py, 0); }\n');
    for (const f of ['palette', 'bird']) fs.copyFileSync(path.join(ART, f + '.ember'), path.join(artMap, 'game', f + '.ember'));
    const mp = await run(KIT, ['play', 'game', '--ticks', '3', '--shots', '2', '--sheet', 'm.png'], baseOpts(artMap));
    check(mp.code === 0 && /hero: the last cell of the sheet shows 32 x 32 pixels around \(40, 60\), where px,py say it is/.test(mp.out), 'play: the sheet gets the hero in its last cell by itself (the globals px,py name the place)');
    const mi = pngInfo(fs.readFileSync(path.join(artMap, 'm.png')));
    const mp2 = await run(KIT, ['play', 'game', '--ticks', '3', '--shots', '2', '--sheet', 'm2.png', '--crop', '40,60'], baseOpts(artMap));
    const mi2 = pngInfo(fs.readFileSync(path.join(artMap, 'm2.png')));
    check(!/hero: the last cell/.test(mp2.out) && mi && mi2 && mi.h > mi2.h, 'play: with --crop the hero cell is not added (control: the sheet with the hero cell is taller, ' + (mi && mi.h) + ' against ' + (mi2 && mi2.h) + ')');
    const artPix = await run(KIT, ['play', 'game', '--ticks', '3', '--shots', '2'], baseOpts(artMap));
    check(artPix.code === 0, 'art: art_map recolours a figure (mapping 9 to 6 draws the bird body red) and the game plays');
    const TITLE = fresh('title');
    write(path.join(TITLE, 'game', 'main.ember'), 'import "palette.ember";\nimport "title.ember";\n@entry fn boot() -> i64 { art_palette(); return 1; }\n@on_tick fn tick() { cls(0); title_draw("GLASS", "HARBOUR", 22, 7, 3, 1); title_rule(22 + 46, 3); }\n');
    for (const f of ['palette', 'title']) fs.copyFileSync(path.join(ART, f + '.ember'), path.join(TITLE, 'game', f + '.ember'));
    const tp = await run(KIT, ['play', 'game', '--ticks', '3', '--shots', '2'], baseOpts(TITLE));
    const tshot = pngInfo(fs.readFileSync(path.join(TITLE, '.ember-kit', 'out', 'shot-000002.png')));
    check(tp.code === 0 && tshot && tshot.w === 480, 'title: the lettering example compiles and draws (' + (tp.out.split('\n')[0] || '').slice(0, 60) + ')');
    // loudness of a tune
    const LOUDTUNE = (lv, bv, arp) => '// @tune t begin  gen=1 mood=upbeat seed=1 rolls=0.0.0.0.0\nfn tune_t() {\n    music(r"""tune t tps 7 key D mode major lead pulse ' + lv + ' bass triangle ' + bv + '\nlead   0...2...4...7...|9...7...4.2.0...|0...2...4...7...|9...7...4...0---\nbass   r.......o.......|r.......f.......|r.......o.......|r.......f...r...\narp    ' + arp + '\ndrums  1...4...2...4...|1...4...2...4...|1...4...2...4...|1...4...2...4.2.\nchords 0304\n    """);\n}\n// @tune t end\n@entry fn boot() -> i64 { tune_t(); return 1; }\n@on_tick fn tick() { cls(1); }\n';
    const ARPON = '----3...----3...|----3...----3...|----3...----3...|----3...----3...', ARPOFF = '----------------|----------------|----------------|----------------';
    const ld = async (lv, bv, arp) => { const d = fresh('loud'); write(path.join(d, 'game', 'main.ember'), LOUDTUNE(lv, bv, arp)); const r = await run(KIT, ['music', 'game'], baseOpts(d)); const m = /loudness: (-?[\d.]+) dB mean/.exec(r.out); return { r, dB: m ? Number(m[1]) : null }; };
    const norm = await ld(7, 8, ARPON), quiet = await ld(1, 1, ARPOFF), loud = await ld(15, 15, ARPON);
    check(norm.dB !== null && norm.dB > quiet.dB + 6 && loud.dB > norm.dB, 'music: the loudness of a tune is measured and follows the volumes (' + quiet.dB + ', ' + norm.dB + ', ' + loud.dB + ' dB)');
    check(/QUIET: the tunes of our games measure between -27 and -15 dB/.test(quiet.r.out) && !/QUIET/.test(norm.r.out), 'music: a very quiet tune is called QUIET (and a normal one is not: control)');
    check(/like the tunes of our games/.test(norm.r.out) || /LOUD/.test(norm.r.out), 'music: a normal tune is compared with the tunes of our games');
  }

  // the story helpers of the game-maker skill: dialogue.ember and readers.mjs, tried on a three-question story
  if (sec('-- story helpers: dialogue.ember and the readers')) {
    const SK = path.join(REPO, 'ai-skills', 'ember-game-maker', 'story');
    const STORY = (ends) => `import "dialogue.ember";
global q: i64 = 0;
global asking: i64 = 0;
global row: i64 = 0;
global ending: i64 = 0;
global offered: i64 = 0;
global a0: i64 = 0;
global a1: i64 = 0;
global a2: i64 = 0;
fn qtext(n: i64) -> u8[] {
    if (n == 0) { return dlg_keep("THE DOOR IS OPEN AND THE HALL BEYOND IT IS LONG AND DARK. DO YOU GO IN?"); }
    if (n == 1) { return dlg_keep("A VOICE ASKS YOUR NAME."); }
    return dlg_keep("IT OFFERS YOU A CUP.");
}
fn nopts(n: i64) -> i64 { return n == 1 ? 3 : 2; }
@entry fn boot() -> i64 { dlg_start(); return 1; }
@on_tick fn tick() {
    cls(1);
    if (ending != 0) { color(15); cursor(20, 60); text("END "); num(ending); }
    else if (asking == 0) {
        let s: u8[] = qtext(q);
        if (dlg_tick(s, q)) { asking = 1; row = 0; offered = nopts(q); }
        dlg_draw(s, 8, 20); dlg_more(60);
    } else {
        if (btnp(3)) { row = (row + 1) % nopts(q); }
        if (btnp(4)) {
            if (q == 0) { a0 = row; }
            if (q == 1) { a1 = row; }
            if (q == 2) { a2 = row; }
            asking = 0; offered = 0; q += 1; dlg_start();
            if (q == 3) { ending = ${ends}; }
        }
        color(14); for (i in 0..nopts(q)) { cursor(20, 80 + i * 10); text(i == row ? "> ANSWER" : "  ANSWER"); }
    }
}
`;
    const READ = `import { explore, everyEnding, answersThatMatter } from './readers.mjs';
function read(g, picks) {
  let n = 0;
  for (;;) {
    for (let i = 0; i < 400 && g.get('asking') === 0 && g.get('ending') === 0; i++) g.hold('a 1, wait 3');
    if (g.get('ending') !== 0) return { ending: g.get('ending'), offered: 0 };
    if (n >= picks.length) return { ending: 0, offered: g.get('offered') };
    for (let i = 0; i < picks[n]; i++) g.press('down');
    g.press('a');
    n++;
  }
}
export const tests = {
  'every ending is reached, and every answer matters': async (game, expect) => {
    const r = await explore(game, read);
    const all = everyEnding(r, [1, 2, 3, 4]);
    expect(all.missing).toEqual([]);
    expect(all.stuck).toEqual([]);
    expect(answersThatMatter(r).idle).toEqual([]);
    expect(r.results.length).toBe(12);
  },
  'a page that was read can be skipped with B, a new one cannot': async (game, expect) => {
    game.wait(2);
    game.hold('b', 3);
    expect(game.get('dlg_typed')).toBeLessThan(game.get('dlg_total'));
    expect(game.get('dlg_lines')).toBeAtLeast(2);
  },
};
`;
    const mkstory = (name, ends, reader = READ) => { const d = fresh(name); fs.mkdirSync(path.join(d, 'tests'), { recursive: true }); write(path.join(d, 'game', 'main.ember'), STORY(ends)); fs.copyFileSync(path.join(SK, 'dialogue.ember'), path.join(d, 'game', 'dialogue.ember')); fs.copyFileSync(path.join(SK, 'readers.mjs'), path.join(d, 'tests', 'readers.mjs')); write(path.join(d, 'tests', 'story.test.mjs'), reader); return d; };
    const good = mkstory('story', 'a0 == 0 ? 1 + a2 : 3 + (a1 == 2 ? 1 : 0)');
    const sg = await run(KIT, ['test'], baseOpts(good));
    check(sg.code === 0 && /2 tests? passed|passed/.test(sg.out), 'story: the readers reach all four endings over 12 whole stories, every answer changes one somewhere, and B does not skip a page not yet read (' + (sg.out.split('\n').filter((l) => /FAIL|fail|expected|Error/.test(l)).join(' | ') || 'ok').slice(0, 500) + ')');
    const ck = await run(KIT, ['check', 'game'], baseOpts(good));
    check(ck.code === 0, 'story: dialogue.ember compiles with the game');
    const idle = await run(KIT, ['test'], baseOpts(mkstory('story2', 'a0 == 0 ? 1 : 3 + (a1 == 2 ? 1 : 0)')));
    check(idle.code !== 0 && /expected \[2\] to equal \[\]|idle/.test(idle.out), 'control: a story whose last question changes nothing is named by the readers (idle answer 2)');
    const lost = await run(KIT, ['test'], baseOpts(mkstory('story3', 'a0 == 0 ? 1 + a2 : 3')));
    check(lost.code !== 0 && /missing|\[4\]/.test(lost.out), 'control: a story with an ending nobody can reach is named (ending 4)');
  }

  // check: the tunes of a game and the scoreboard
  if (sec('-- check: tunes and the scoreboard')) {
    const TUNES = path.join(REPO, 'ai-skills', 'ember-music', 'tunes');
    const mk = (name, tunes, body, extra = '') => {
      const d = fresh(name);
      for (const t of tunes) write(path.join(d, 'game', t + '.ember'), fs.readFileSync(path.join(TUNES, { title: 'title_adventure', drive: 'play_drive', basalt: 'danger_riff' }[t] + '.ember'), 'utf8'));
      write(path.join(d, 'game', 'main.ember'), tunes.map((t) => 'import "' + t + '.ember";\n').join('') + extra + '@entry\nfn boot() -> i64 { ' + body.boot + ' return 1; }\n@on_tick\nfn tick() { cls(1); ' + (body.tick || '') + ' }\n');
      return d;
    };
    const one = await run(KIT, ['check', 'game'], baseOpts(mk('tune1', ['title'], { boot: 'tune_title();' })));
    check(one.code === 0 && /hint: One tune for everything: title is played from boot\(\) \(main\.ember:\d+\)/.test(one.out) && /the title, the play, the danger and the end/.test(one.out), 'check: one tune for everything is named, with where it is played, and the four moments');
    const three = await run(KIT, ['check', 'game'], baseOpts(mk('tune3', ['title', 'drive', 'basalt'], { boot: 'tune_title();', tick: 'if (frame() == 50) { tune_drive(); } if (frame() == 90) { tune_basalt(); }' })));
    check(three.code === 0 && !/One tune for everything|same function|nothing plays/.test(three.out), 'check: three tunes started at three moments get no tune hint (control for the hints above and below)');
    const same = await run(KIT, ['check', 'game'], baseOpts(mk('tune3b', ['title', 'drive', 'basalt'], { boot: 'tune_title(); tune_drive(); tune_basalt();' })));
    check(same.code === 0 && /All 3 tunes are started in the same function, boot\(\)/.test(same.out) && /title is played from boot/.test(same.out), 'check: tunes that are all started in one place are named, each with its place');
    const lost = await run(KIT, ['check', 'game'], baseOpts(mk('tune3c', ['title', 'drive'], { boot: 'tune_title();' })));
    check(lost.code === 0 && /Tunes that nothing plays: drive/.test(lost.out) && /title is played from boot/.test(lost.out), 'check: a tune that nothing plays is named next to the ones that are played');
    const none = await run(KIT, ['check', 'game'], baseOpts(mk('tune0', [], { boot: '' })));
    check(none.code === 0 && /no music/.test(none.out) && !/One tune for everything/.test(none.out), 'check: no tune at all still says so (and not "one tune")');
    const sc = (extra, body) => mk('score', [], { boot: 'score = 0;', tick: body || 'score += 1; num(score);' }, 'global score: i64 = 0;\n' + (extra || ''));
    const noSend = await run(KIT, ['check', 'game'], baseOpts(sc()));
    check(noSend.code === 0 && /hint: The game counts "score" and never sends it to the scoreboard/.test(noSend.out) && /lb_submit\("PLAYER", score\)/.test(noSend.out) && /sent = 0;/.test(noSend.out), 'check: a game with a score that never reaches the scoreboard gets one hint with the two lines');
    const sends = await run(KIT, ['check', 'game'], baseOpts(sc('', 'score += 1; if (score > 99) { lb_submit("AAA", score); }')));
    check(sends.code === 0 && !/never sends it to the scoreboard/.test(sends.out), 'check: a game that sends its score says nothing (control)');
    const plain = await run(KIT, ['check', 'game'], baseOpts(mk('noscore', [], { boot: '', tick: 'rect(1, 1, 4, 4);' })));
    check(plain.code === 0 && !/scoreboard/.test(plain.out), 'check: a game without a score says nothing about the scoreboard (control)');
    // a pretend scoreboard, a crop of the hero, a flat picture without a shader
    const BOARD = 'global st: i64 = 0;\nglobal cnt: i64 = 0;\nglobal mine: i64 = 0;\nglobal avail: i64 = 0;\nglobal px: i64 = 60;\nglobal py: i64 = 70;\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() {\n    cls(1);\n    avail = lb_available();\n    if (avail != 0) {\n        if (frame() == 5) { lb_fetch(""); }\n        if (frame() == 100) { lb_submit("PLAYER", 9500); }\n        st = lb_status(); cnt = lb_count(); mine = lb_my_rank();\n    }\n    color(15); rect(px, py, 16, 16);\n}\n';
    const bd = fresh('board');
    write(path.join(bd, 'game', 'main.ember'), BOARD);
    const watchAt = (out, t, name) => { const m = new RegExp('t' + t + ' [^\\n]*\\b' + name + '=(-?\\d+)').exec(out); return m ? Number(m[1]) : null; };
    const bp = async (mode, kit = KIT) => run(kit, ['play', 'game', '--ticks', '160', '--shots', '20,60,160', '--watch', 'avail,st,cnt,mine'].concat(mode ? ['--board', mode] : []), baseOpts(bd));
    const b0 = await bp(null), bFull = await bp('full'), bEmpty = await bp('empty'), bBroken = await bp('broken'), bOn = await bp('on');
    check(watchAt(b0.out, 20, 'avail') === 0 && !/scoreboard \(pretend/.test(b0.out), 'play: without --board the game is offline (lb_available() is 0)');
    check(watchAt(bFull.out, 20, 'avail') === 1 && watchAt(bFull.out, 20, 'st') === 1 && watchAt(bFull.out, 60, 'st') === 2 && watchAt(bFull.out, 60, 'cnt') === 20, 'play --board full: the game is online, waits (status 1) and then sees twenty names (status 2)');
    check(watchAt(bEmpty.out, 60, 'st') === 2 && watchAt(bEmpty.out, 60, 'cnt') === 0, 'play --board empty: ready, and no name on it');
    check(watchAt(bBroken.out, 60, 'st') === 3 && watchAt(bBroken.out, 60, 'cnt') === 0, 'play --board broken: the request fails (status 3)');
    check(/1 submission: PLAYER 9500 on "main" at tick 100/.test(bFull.out) && watchAt(bFull.out, 160, 'mine') === 13, 'play --board: what the game sent is listed, and its rank among the twenty is worked out (13)');
    check(watchAt(bOn.out, 160, 'mine') === 6, 'play --board on: five names (16400 and up), so 9500 comes sixth');
    const bDeaf = await bp('full', mutant('boardpump', '    if (this.lb) this.pumpBoard();\n', ''));
    check(watchAt(bDeaf.out, 60, 'st') !== 2, 'control: a kit that never answers leaves the game waiting (the check above notices)');
    const bBad = await run(KIT, ['play', 'game', '--ticks', '5', '--board', 'sideways'], baseOpts(bd));
    check(bBad.code !== 0 && /--board is on, full, empty, broken or off/.test(bBad.out + bBad.err), 'play: a board mode that does not exist is refused with the list');
    const cr = await run(KIT, ['play', 'game', '--ticks', '8', '--shots', '5', '--crop', 'px,py'], baseOpts(bd));
    const crf = (/crop: (\S+crop-000005\.png)/.exec(cr.out) || [])[1];
    const cri = crf ? pngInfo(fs.readFileSync(path.join(bd, crf))) : null;
    check(cr.code === 0 && cri && cri.w === 128 && cri.h === 128 && /32 x 32 pixels around px,py, at 4 times/.test(cr.out), 'play --crop px,py: a picture of 32 x 32 pixels around the hero at four times its size (128 x 128)');
    const crBad = await run(KIT, ['play', 'game', '--ticks', '8', '--crop', 'px'], baseOpts(bd));
    check(crBad.code !== 0 && /--crop wants X,Y/.test(crBad.out + crBad.err), 'play: --crop with one number is refused');
    const FLAT = '@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(2); color(5); rect(80, 0, 80, 144); color(15); rect(20, 60, 12, 12); }\n';
    const FLATSH = '@shader fn sky(x: f32, y: f32) -> i64 { return 1 + (y / 48.0) as i64; }\n@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { shade(sky); color(15); rect(20, 60, 12, 12); }\n';
    const fd = fresh('flat'), sd = fresh('flatsh');
    write(path.join(fd, 'game', 'main.ember'), FLAT); write(path.join(sd, 'game', 'main.ember'), FLATSH);
    const fp = await run(KIT, ['play', 'game', '--ticks', '40', '--shots', '10,30'], baseOpts(fd)), sp = await run(KIT, ['play', 'game', '--ticks', '40', '--shots', '10,30'], baseOpts(sd));
    check(/no @shader in this game, and one flat colour covers [45]\d percent of the picture or more in every shot \(in the last one it spans x \d+ to \d+, y 0 to 143\)/.test(fp.out) && !/no @shader in this game/.test(sp.out), 'play: a game without @shader and a flat colour over a third of every shot is told so, with the place of the flat area (a game with a shader is not)');
    const fc = await run(KIT, ['check', 'game'], baseOpts(fd));
    check(/hint: Ground: flat or shader\?/.test(fc.out) && /ground_set\(GROUND_SNOW/.test(fc.out) && !/hint: Ground: flat or shader/.test((await run(KIT, ['check', 'game'], baseOpts(sd))).out), 'check: no @shader is a hint that names ember-look (and a game with one gets none)');
    const STILL = '@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(2); color(15); rect(20, 60, 12, 12); }\n', GROWS = '@entry fn boot() -> i64 { return 1; }\n@on_tick fn tick() { cls(2); color(15); rect(0, 60, frame() / 6 + 1, 20); }\n';
    const st = fresh('still'), gr = fresh('grows');
    write(path.join(st, 'game', 'main.ember'), STILL); write(path.join(gr, 'game', 'main.ember'), GROWS);
    const stp = await run(KIT, ['play', 'game', '--ticks', '900'], baseOpts(st)), grp = await run(KIT, ['play', 'game', '--ticks', '900'], baseOpts(gr));
    check(/note: nothing new to see or hear from tick \d+ to \d+ \(1\d seconds\)/.test(stp.out) && !/nothing new to see or hear/.test(grp.out), 'play: a long stretch of the same picture is named ("nothing new to see or hear for N seconds"); a picture that keeps changing is not');
    const deaf = await run(mutant('tunehint', "if (mains.length === 1) hints.push(", "if (false) hints.push("), ['check', 'game'], baseOpts(mk('tune1m', ['title'], { boot: 'tune_title();' })));
    check(!/One tune for everything/.test(deaf.out), 'control: a kit that does not say it finds no hint (the check above notices)');
  }

  await live.close();
  process.exit(finish('agent_kit_test'));
})().catch((e) => { console.log('agent_kit_test: FAIL ' + (e && e.stack || e)); process.exit(1); });

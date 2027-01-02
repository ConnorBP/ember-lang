// What a person does on the console page, as expressions for the page (ev of ../display/gl/cdp.mjs): the page checks open a game, a tool, a menu the way the page lets a
// person do it, by pressing what is on the page, and never by setting something behind it. A library, not a check; ui_check.mjs does the same with real presses.
const q = (x) => JSON.stringify(x);

// a game of the Open panel (the button with the game's name); 'launcher' is the start menu, the last button of that list
export const openGame = (id) => `(function () {
  document.getElementById('btnGame').click();
  const b = document.querySelector(${q(id === 'launcher' ? '.dlg-open-game [data-act=start]' : '.dlg-open-game [data-game="' + id + '"]')});
  if (!b) { const all = Array.prototype.map.call(document.querySelectorAll('.dlg-open-game [data-game]'), function (x) { return x.dataset.game; }); EP.Ui.closeAll('quiet'); if (EP.App.state.cartId === ${q(id)}) return ${q(id)}; throw new Error('no ${id} in the Open panel: ' + all.join(',')); }
  b.click(); return ${q(id)};
})()`;
// what the Open panel lists: [{ id, title, mine, now, sub }], the visitor's own games first
export const GAMES = `(function () {
  document.getElementById('btnGame').click();
  const l = Array.prototype.map.call(document.querySelectorAll('.dlg-open-game [data-game]'), function (b) { const s = b.querySelector('.og-sub'); return { id: b.dataset.game, title: b.querySelector('.og-name').textContent, mine: !!b.closest('.og-row'), now: b.getAttribute('aria-current') === 'true', sub: s ? s.textContent : '' }; });
  EP.Ui.closeTop('quiet'); return l;
})()`;
export const TITLE = "document.getElementById('gameTitle').textContent";
// one thing of the menu of an own game in the Open panel: 'rename', 'copy', 'delete'
export const gameMenu = (id, act) => `(function () {
  document.getElementById('btnGame').click();
  const r = document.querySelector(${q('.dlg-open-game [data-game="' + id + '"]')}).closest('.og-row'); r.querySelector('.og-more > .tb-btn').click(); r.querySelector(${q('[data-act=' + act + ']')}).click(); return true;
})()`;
// the first row of the Open panel: 'new', 'file', 'paste'
export const openAct = (act) => `(function () { document.getElementById('btnGame').click(); document.querySelector(${q('.dlg-open-game [data-act=' + act + ']')}).click(); return true; })()`;
// a tool by its tab (a phone has it in its sheets): code, sprites, map, palette, music, saves, docs, log
const TABS = { code: 'tabCode', sprites: 'btnSprite', map: 'btnMap', palette: 'btnPalette', music: 'tabMusic', saves: 'btnSaves', docs: 'tabDocs', log: 'tabLog' };
export const tool = (name) => `(function () { if (EP.App.phone && EP.App.phone.active()) EP.App.phone.openTool(${q(name)}); else document.getElementById(${q(TABS[name])}).click(); return true; })()`;
// one thing of the Share dialog: 'link', 'ember', 'project', 'handheld', 'embed', 'code'
export const SHARE = "document.getElementById('btnShare').click()";
// the menu of the three dots, and "Put the original back" in it with its answer ('file', 'game' or 'cancel')
export const revert = (answer) => `(function () { document.getElementById('btnRevert').click(); const b = document.querySelector(${q('.dlg-ask [data-value=' + answer + ']')}); if (!b) throw new Error('the question has no answer ${answer}: ' + document.querySelector('.dlg-ask').textContent); b.click(); return true; })()`;

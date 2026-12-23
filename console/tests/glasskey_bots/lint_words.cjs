// lint_words.cjs - the word lists of the GLASSKEY HALL lints (copied from ROMI'S CASTLE, plan 8.3). This is the ONE file the lints exempt, so the plan and the
// tests never spell these words out. Every entry is matched as a whole word (or whole phrase), in any case.
'use strict';

// Romi's pronouns are unknown: no gendered pronoun may stand in game text, comments, tests, docs or the plan. Use "Romi" or they/them.
const PRONOUNS = ['he', 'him', 'his', 'himself', 'she', 'her', 'hers', 'herself', "he's", "she's"];

// 0.2: the names of the two classic castle and platform series and their characters; the well-known modern ability-gated platformers and
// their characters; the classic horizontal and vertical shooter series and their ships; the well-known piano-tile games.
const FORBIDDEN = [
  // the classic castle series and the classic platform series, with their characters
  'castlevania', 'belmont', 'dracula', 'alucard', 'symphony of the night', 'mario', 'luigi', 'bowser', 'koopa', 'goomba', 'yoshi', 'wario',
  'super mario', 'princess peach', 'toadstool', 'donkey kong', 'kirby', 'zelda', 'metroid', 'samus', 'megaman', 'mega man',
  // the modern ability-gated platformers (the insect-kingdom one and its peers) and their characters and places
  'hollow knight', 'hallownest', 'silksong', 'hornet', 'quirrel', 'ori and the', 'shovel knight', 'celeste', 'dead cells', 'axiom verge',
  'blasphemous', 'bloodstained', 'guacamelee', 'metroidvania',
  // the classic shooter series and their ships
  'gradius', 'vic viper', 'r-type', 'xevious', 'galaga', 'galaxian', 'raiden', 'darius', 'thunder force', 'twinbee', 'parodius', 'ikaruga',
  'touhou', 'salamander', 'life force', 'lifeforce', 'axelay', 'space invaders', 'defender', 'tyrian', 'sinistar',
  // the well-known piano-tile games
  'piano tiles', 'magic tiles', 'dont tap the white tile', "don't tap the white tile", 'white tiles', 'white tile', 'black tiles',
];

// whole-word matching of one entry, any case; entries with spaces or apostrophes match as phrases. Only letters and digits are word
// characters: an apostrophe or an underscore next to a word does not hide it (she'd, 'her', her_x, HER'S all hit).
function wordRegex(w) {
  const esc = w.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  return new RegExp('(^|[^A-Za-z0-9])' + esc + '($|[^A-Za-z0-9])', 'i');
}
const PRONOUN_RES = PRONOUNS.map((w) => ({ w, re: wordRegex(w) }));
const FORBIDDEN_RES = FORBIDDEN.map((w) => ({ w, re: wordRegex(w) }));

// scan one text: [{ line, word }] for every line that holds one of the words
function scan(text, entries) {
  const hits = [];
  text.split('\n').forEach((ln, i) => { for (const e of entries) if (e.re.test(ln)) hits.push({ line: i + 1, word: e.w }); });
  return hits;
}
const scanPronouns = (text) => scan(text, PRONOUN_RES);
const scanForbidden = (text) => scan(text, FORBIDDEN_RES);

module.exports = { PRONOUNS, FORBIDDEN, scanPronouns, scanForbidden };

'use strict';
// The number of bundled games, read from bundled_games.txt (the one place it is written). Not an input of the web modules.
const fs = require('fs');
const path = require('path');
const text = fs.readFileSync(path.join(__dirname, 'bundled_games.txt'), 'utf8');
const m = /^games (\d+)$/m.exec(text);
if (!m) throw new Error('bundled_games.txt has no "games N" line');
const games = Number(m[1]);
module.exports = { games, carts: games + 1 };   // carts: the games and launcher.ember

// node window/host/wrap_audio.mjs - reads web/console/audio.js (the console's player, unchanged) and writes window/host/audio_player.gen.mjs, a module with one
// export, AudioPlayer, which is the file's EP.Audio. The file runs inside a function and gets a window of its own (an object with EP and, looked up
// when it is asked for, AudioContext), so that nothing is added to the page's window. The written file is not in the repository (.gitignore).
import fs from 'node:fs';

const here = (f) => new URL(f, import.meta.url);
export function wrap(text) {
  if (!/EP\.Audio = \{ create: create \};/.test(text)) throw new Error('web/console/audio.js has changed: EP.Audio = { create } not found');
  return `// audio_player.gen.mjs - made from web/console/audio.js by window/host/wrap_audio.mjs. Do not edit; it is not in the repository.
function makeAudioPlayer() {
  const win = {
    // the filter modules (a classic script the page loads, filterModules) put EP.FilterModules on the page's own window: it is read from there
    EP: { get FilterModules() { return globalThis.EP && globalThis.EP.FilterModules; } },
    get AudioContext() { return globalThis.AudioContext; },
    get webkitAudioContext() { return globalThis.webkitAudioContext; },
  };
  (function (window) {
${text.split('\n').map((l) => (l ? '    ' + l : l)).join('\n')}
  })(win);
  return win.EP;
}
const audioEP = makeAudioPlayer();
export const AudioPlayer = audioEP.Audio;
`;
}
if (import.meta.url === new URL('file://' + process.argv[1]).href) {
  const text = fs.readFileSync(here('../../web/console/audio.js'), 'utf8');
  fs.writeFileSync(here('audio_player.gen.mjs'), wrap(text));
  console.log('wrote window/host/audio_player.gen.mjs');
}

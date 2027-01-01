// node window/host/wrap_audio.mjs - reads web/console/audio.js (the console's player, unchanged) and writes window/host/audio_player.gen.mjs, a module with one
// export, AudioPlayer, which is the file's EP.Audio with a close() more. The file runs inside a function and gets a window of its own (an object with EP and, looked up
// when it is asked for, AudioContext), so that nothing is added to the page's window, and so that the contexts it makes can be closed: the console's player lives as
// long as its page and only suspends its own, but a page may mount a hundred games one after another. The written file is not in the repository (.gitignore).
import fs from 'node:fs';

const here = (f) => new URL(f, import.meta.url);
export function wrap(text) {
  if (!/EP\.Audio = \{ create: create \};/.test(text)) throw new Error('web/console/audio.js has changed: EP.Audio = { create } not found');
  return `// audio_player.gen.mjs - made from web/console/audio.js by window/host/wrap_audio.mjs. Do not edit; it is not in the repository.
function makeAudioPlayer(made) {
  const win = {
    // the filter modules (a classic script the page loads, filterModules) put EP.FilterModules on the page's own window: it is read from there
    EP: { get FilterModules() { return globalThis.EP && globalThis.EP.FilterModules; } },
    get AudioContext() {
      const Context = globalThis.AudioContext || globalThis.webkitAudioContext;
      return Context && function () { const c = new Context(); made.push(c); return c; };
    },
  };
  (function (window) {
${text.split('\n').map((l) => (l ? '    ' + l : l)).join('\n')}
  })(win);
  return win.EP.Audio;
}
export const AudioPlayer = {
  create(options) {
    const made = [], player = makeAudioPlayer(made).create(options);
    return { ...player, close() { for (const c of made.splice(0)) if (c.state !== 'closed') c.close().catch(() => {}); } };
  },
};
`;
}
if (import.meta.url === new URL('file://' + process.argv[1]).href) {
  const text = fs.readFileSync(here('../../web/console/audio.js'), 'utf8');
  fs.writeFileSync(here('audio_player.gen.mjs'), wrap(text));
  console.log('wrote window/host/audio_player.gen.mjs');
}

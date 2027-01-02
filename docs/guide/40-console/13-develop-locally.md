# Develop Carts Locally

The native Ember Pocket program (`ember_pocket_native`, the Linux handheld and desktop build) can watch a game's
file and swap every change into the running game, so you see an edit without a restart and without losing where
the game was. The web console's editor does the same through its **Run** button; this page is for working on a
`.ember` file in your own editor.

## 1. Start with `--watch`

```
ember_pocket_native --watch my_game.ember
```

The program runs `my_game.ember` as a draft (it is never synced with the Market) and looks at the file's time and
size every 200 ms. When the file has changed and has stood still for one more look (an editor that saves in
several steps is waited out), the new text is swapped into the running game with the console's hot swap:

- the globals that kept their name and type keep their value (a counter goes on counting; a map you were
  standing in is still there);
- `@on_reload` runs, so you can rebuild anything that was derived from code;
- `@entry` does not run again, and the game is not started over.

On the screen nothing flickers: the next picture is the new version's. The program prints one `SWAP` line with how
many globals were kept, added and reset.

## 2. When the change has a mistake

A file that does not compile does no harm. The old version keeps running, exactly as it was, and the program
shows a **NOT SWAPPED** screen over the game with the line and the reason (`LINE 6`, `PARSE: UNEXPECTED TOKEN ';'`).
Fix the file and save it again: the good save swaps in and the screen goes by itself (or press **A** on OK first
and play the old version meanwhile). The same holds for a change that compiles but stops the game, in a tick or in
`@on_reload`: the usual stop screen shows the trap with its line, and the mended file swaps in while that screen
is up, with the game's globals as they were. While the pause screen or the settings are up no swap happens; a
change you saved meanwhile is taken when the screen closes.

## 3. What to know

- One file is watched: the game's own `.ember` file. A game made from several files is joined by the bundling
  tool (`node tools/bundle_carts.cjs`); run `--watch` on the joined file it writes. The screens then name the
  file and the line in it (`LINE 12 OF WORLD.EMBER`).
- `--watch` works with a window (not `--headless`). `EMBER_POCKET_WATCH_MS` changes the 200 ms look (20 to 5000).
- The settings of the screen (look, border, volume) are the player's own and are kept in `settings.txt` beside the
  saves; see [Ember Pocket](00-ember-pocket.md) and `docs/LINUX_HANDHELD.md`. **F2** opens them from the keyboard.
- A swap keeps the game's globals, not the picture it drew: change what a game draws and the next picture shows it.

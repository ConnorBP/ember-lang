CINDERBOX   version 0.1 (test build)
A filter plugin with four classic-style filters on a small game-console screen:
HOWL, CASCADE, PRISM and SQUELCH. Two filter slots in a row (A then B), 26 ready-made
sounds, and a CODE page where you can read the filters and write your own.

WHAT YOU GET
  Cinderbox.vst3   the plugin (VST3 format, stereo or mono, any common sample rate)

WHERE TO FIND IT IN YOUR MUSIC PROGRAM
  Cakewalk by BandLab / Sonar: Preferences, VST Settings, Scan. It appears under Audio FX.
  Cubase: after a restart it is under Filter in the insert list. If it is missing, open Studio,
          VST Plug-in Manager, and check that it is not on the blocklist.
  FL Studio: Options, Manage plugins, Find more plugins. Put it on a mixer track.
          If the window looks blurry, turn on "DPI aware" in the plugin's wrapper settings.
  (These menu names are from memory. Whoever tries each program first should correct them here.)

HOW TO USE IT
  The window has three pages (tabs at the bottom): CARTS, SOUND and CODE.
  CARTS  Click a cart to put that filter in the slot. A and B (top left) choose the slot.
         Double-click a cart to go straight to its knobs.
  SOUND  The picture is the filter's real response, measured while you turn the knobs.
         Drag a knob up and down. Hold Shift for fine steps. Double-click (or Ctrl-click,
         Command-click on a Mac) puts a knob back to its starting value. The mouse wheel works
         too, and so do the arrow keys after you click a control. MIX blends the filtered
         sound with the original. LIMITER is a safety ceiling for the output; leave it on.
  The name box at the top: click it for the 26 sounds, or use the < > arrows (or the Page Up
         and Page Down keys). SAVE AS keeps your own sound as a small text file.
  Every control is also in your music program's own parameter list, so you can automate it.
  A star next to a sound's name means you changed it since you loaded it.
  The plugin delays the sound by 134 samples (about 3 ms) and tells your program, which lines
  everything up by itself.

CODE PAGE: THE FILTERS ARE PROGRAMS
  Each filter is a short program in the Ember language. The CODE page shows the real source,
  coloured. EDIT A COPY writes a copy into your Cinderbox folder and opens it in your text
  editor (Notepad on Windows unless you have chosen a program for .ember files; TextEdit on a Mac). Save the file and you hear the change within a quarter of a second, while the sound
  keeps playing. If you make a mistake, the line is marked and the last good version keeps
  playing. + NEW starts a small script of your own. The OPEN FOLDER button on the CODE page shows
  your Cinderbox folder in your file browser. A script that is too heavy to keep up with the sound at the
  sample rate you are using is refused or switched off, and the page says TOO SLOW; the four filters that
  come with the plugin are not too heavy at any rate from 44.1 to 192 kHz when Quality allows it
  (at 192 kHz the Good quality of Prism needs a fast computer). Your Cinderbox folder is:

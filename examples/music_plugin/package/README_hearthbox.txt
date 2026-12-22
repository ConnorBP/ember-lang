HEARTHBOX   version 0.1 (test build)
A music generator you play from your music program. It makes a short tune (lead, bass, arpeggio, chords, drums), follows
your program's tempo, loop and position, starts and stops with it, and sends the notes out as MIDI as well as playing its
own sound. Put it on an instrument track and press play.

MAKING A TUNE IN THREE CLICKS (page MAKE)
  1. Click a mood: CALM, TENSE, UPBEAT or WISTFUL. A new tune is made at once.
  2. Click NEW SEED until you like it. (A key button or the MODE button changes the key or the scale.)
  3. Click LISTEN to hear it without pressing play in your program. STOP ends it.
  LOCK keeps a part when you make a new tune; REROLL makes just that part again; UNDO goes back. SLIDE, ARP and DRUMS
  switch those on or off. BARS sets the length (1, 2, 4 or 8). VARY lets the loop change a little on every pass, so a
  long loop does not repeat. SAVE MIDI writes the tune as a .mid file (see below).

THE PAGES (tabs at the bottom)
  MAKE     mood, key, scale, seed, the five parts with REROLL and LOCK, UNDO, SAVE MIDI, LISTEN.
  PARTS    a strip for each part: mute (M), solo (S), level, pan, filter. Click a strip to shape that part below it:
           wave, octave, voices, detune, sub, length, and the filter (Howl, Cascade, Prism or Squelch) with its knobs.
           The mix, pan and filters work in the Studio sound; the Console sound is the plain sound of the Ember console.
  PATTERN  the notes, two bars at a time, the playing step lit. Click the grid to put a note, drag along a row to hold it,
           right click to erase. The SLIDE tool turns the step before a note into a slide into that note. Every click
           changes the tune text.
  TUNE     the tune as text, which you can edit with the sound running. Click in it and type. Rows keep their width, so
           typing replaces a step; on the other lines you can insert and delete. If the text is not a tune the error is
           shown at its line and the last good tune keeps playing. Ctrl-Z undoes. SAVE FILE and LOAD FILE use a .tune file
           in your Hearthbox folder, so you can also edit it in your own text editor and load it again.
  SETUP    Sound (Console or Studio), Outputs (Mix, or a stereo output for each part), MIDI Out, Speed, where the tune
           starts, when a new tune takes over, Section, Keys, Transpose, the safety limiter (ceiling and release).

TUNES (the box at the top, or Page Up and Page Down)
  Eighteen to start from: six in the Console sound (the tunes of the Ember Music tool, note for note) and twelve in the
  Studio sound, each with its own filters and levels. SAVE THIS keeps your own as a small text file in your Hearthbox folder.

THE NOTES AS MIDI
  MIDI Out (on by default) sends the notes on a MIDI output: lead channel 1, bass 2, arp 3, chords 4, drums 10. Slides are
  overlapping notes. How to take them into another track depends on your program (see the list above). SAVE MIDI always works:
  it writes  <tune name>_<mood>_<seed>.mid  (one named track for each part, 480 to the quarter note) to your Hearthbox
  folder. Drag that file into your project.

OUTPUTS
  The main output is the mix. Set Outputs to Separate and turn on the extra outputs in your program to get lead, bass, arp,
  chords and drums on their own stereo outputs. A limiter on every output keeps a mistake from hurting your speakers; leave it on.
  The chords of the Studio presets are set low or off by default (Chords level is at its floor): raise it to hear them.

FILES AND MIDI
  SAVE MIDI, SAVE FILE and SAVE THIS write to the Hearthbox folder inside your Documents folder (on Windows the one Explorer
  shows, OneDrive's backup included). SETUP has an OPEN FOLDER button. SAVE MIDI writes the host's last tempo, and four passes
  when Vary is on, so the variations of later passes are in the file. The chords are sent and saved as MIDI whatever their
  level (it sits at its floor by default, which makes no sound); muting a part, or soloing another, also takes it out of the
  MIDI. Keys defaults to Key mode with MIDI Out on: a program that feeds this plugin's MIDI output back into its input would
  re-key the tune; switch Keys off or MIDI Out off there. In FL Studio turn off Smart Disable for Hearthbox: it plays
  without any note input, and Smart Disable would stop it.

NOT IN THIS BUILD YET
  Dragging the .mid file out of the window (use SAVE MIDI), the key modes Trigger and Play lead, Arp Grid Even, your own
  scripts as part filters, editing the other sections of a tune in PATTERN (the TUNE page has them), a hand test in a real
  music program. Four filters at once take a good part of one processor core; use one or two. (Quality Auto already means Eco, so setting Eco changes nothing.)

HEARTHBOX  (version 0.1, test build)
A music generator you play from your music program. It makes a short tune (lead, bass, arpeggio, chords, drums), follows
your program's tempo, loop and position, and sends the notes out as MIDI as well as playing its own sound.

INSTALL (Windows)
  Copy the folder  Hearthbox.vst3  (the whole folder) to
      C:\Program Files\Common Files\VST3
  and confirm the question Windows asks. Then let your music program scan for new plugins.

INSTALL (Mac)
  Copy  Hearthbox.vst3  to  /Library/Audio/Plug-Ins/VST3
  (or to ~/Library/Audio/Plug-Ins/VST3 for just your own user).
  If the Mac says the file cannot be checked, open Terminal and run this once:
      xattr -dr com.apple.quarantine /Library/Audio/Plug-Ins/VST3/Hearthbox.vst3

USING IT
  Put it on an instrument track and press play. The window has a mood (calm, tense, upbeat, wistful), a key, a mode and a
  seed. NEW TUNE makes a tune from them; NEW SEED tries another one. Every part has LOCK (keep this part when the tune is
  made again) and REROLL (make just this part again). SAVE MIDI writes the tune as a .mid file to
  Documents/Hearthbox. Everything in the window is also in your program's parameter list, so it can be automated.

  The tune plays on your program's clock: tempo changes, loops and jumps are followed, and it starts and stops with the
  transport. A step of the tune is a sixteenth note.

OUTPUTS
  The main output is the mix. Switch Outputs to Separate and turn on the extra outputs in your program to get the lead,
  bass, arp, chords and drums on their own stereo outputs (to put your own effects on them). MIDI Out sends the notes
  on a MIDI output (lead channel 1, bass 2, arp 3, chords 4, drums 10) that you can route to another instrument.

SOUND
  Console is the sound of the Ember console. Studio gives each part its own level, pan and filter and a gentler master.
  The plugin has a safety limiter on every output.

WHAT THIS BUILD DOES NOT HAVE YET
  The console-style menu (this window is a plain test screen), dragging a .mid file out of the window, undo, and the
  key modes Trigger and Play lead.

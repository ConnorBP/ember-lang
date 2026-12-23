INSTALL (macOS, Apple Silicon)
  1. Copy  Cinderbox.vst3  to  /Library/Audio/Plug-Ins/VST3
     (or to ~/Library/Audio/Plug-Ins/VST3 for just your own user).
  2. This build is signed only on the computer that made it, not by Apple. If the Mac says it cannot
     be checked, open Terminal once and run:
         xattr -dr com.apple.quarantine /Library/Audio/Plug-Ins/VST3/Cinderbox.vst3
     If it still will not load, run:
         codesign --force --deep -s - /Library/Audio/Plug-Ins/VST3/Cinderbox.vst3
  3. Start your music program and let it scan for new plugins.

YOUR OWN SCRIPTS ON A MAC
  The four built-in filters are ready-made and always work. Scripts you write are turned into machine
  code while the plugin runs, and a Mac only allows that when the music program says so. If yours
  does not, the CODE page says "THIS HOST DOES NOT ALLOW NEW CODE", the sound passes through
  untouched and nothing else is affected.

YOUR FILES
  Your own presets and scripts go in the Cinderbox folder:
      ~/Music/Cinderbox
  It is made the first time you save something. The OPEN FOLDER button on the CODE page opens it.

=====TAIL=====
NOT IN THIS BUILD YET
  Intel Macs (this is an Apple Silicon build), right-click menus, a scope display. Not yet tried in
  a music program; it passes the automatic tests of its own test host.

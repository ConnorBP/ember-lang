      Documents\Cinderbox        (the Documents folder that Explorer shows you, even if OneDrive keeps it;
                                      made the first time you save something)

INSTALL (Windows 10 or 11, 64-bit)
  1. Copy the whole folder  Cinderbox.vst3  (not just the file inside) to
         C:\Program Files\Common Files\VST3
     and confirm the question Windows asks.
  2. Start your music program and let it scan for new plugins.
  There is nothing else to install. The plugin is one file and uses only what Windows already has.
  If Windows SmartScreen or your antivirus asks about it: the file is not signed yet, so this is
  expected. Choose "More info", then "Run anyway", or tell your antivirus to trust the folder.

IF SOMETHING GOES WRONG
  The plugin never makes your program stop: if one of your own scripts goes wrong, only that
  script is switched off and the page says why. If the program cannot find the plugin, check
  that the whole Cinderbox.vst3 FOLDER is inside the VST3 folder above.

NOT IN THIS BUILD YET
  Right-click menus, a scope display, a Mac-style installer. This build has not been tried
  in Cakewalk, Cubase or FL Studio yet; it passes the automatic tests of its own test host.

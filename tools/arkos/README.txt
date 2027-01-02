Ember Pocket for ArkOS and EmuELEC handhelds
============================================

What this is
  Ember Pocket is a small game console that runs on your handheld. It starts with a menu of games. The games are
  plain files in the folder emberpocket/scripts. Nothing else on the card is changed.

How to start it
  1. Switch the handheld on and open the system called PORTS (some menus call it "Ports" or "PortMaster").
  2. Pick "Ember Pocket" and press A. If you do not see it, open the menu (Start) and choose
     "Update gamelists", or restart EmulationStation, or switch the handheld off and on once.
  3. Pick a game with the D-pad and press A.

How to leave a game
  Hold Select and Start together for a moment. That takes you back to the Ember Pocket menu.
  Hold them again in the menu to leave Ember Pocket and return to the Ports list.

Buttons
  D-pad or left stick: move       A: do / start       B: back       Start: pause       Select: select

Where the files are (you do not need this to play)
  Ports folder on the card (the partition that also holds folders such as gba, snes, ports):
    Ember Pocket.sh               the entry you see in the Ports list
    emberpocket/ember_pocket_native   the program
    emberpocket/scripts/          the games: NAME.ember, and NAME.bmp for the little picture (up to 32 x 32)
    emberpocket/saves/            saves of the games that keep them there
    emberpocket/log.txt           what happened at the last start (send this when something does not work)
    emberpocket/ember.conf        your own settings, optional, see below

Adding or updating games
  Put the NAME.ember file (and NAME.bmp, if you have a picture) into emberpocket/scripts and start Ember Pocket again.
  The web editor can do it for you: Share, then "Export for handheld", then unzip the file onto the card.
  Unzip into the TOP folder of the games partition. When the computer asks about files that exist already, say
  "Yes to all" / "Replace all": only the program, the launcher and games of the same name are replaced.
  Your saves are never in the zip and never touched.

Saves
  A save lies beside its game (scripts/) or in saves/. Updating Ember Pocket or adding games does not delete saves.
  To keep a copy, copy emberpocket/saves and the *.sav and *.epsav files in emberpocket/scripts.

Settings (optional)
  Make a text file emberpocket/ember.conf with lines like:
    EMBER_POCKET_DISPLAY=soft       (soft, crt, or off: the look of the picture)
    EMBER_POCKET_BORDER=handheld    (handheld or full)
    EMBER_POCKET_STATUS=on          (on or off: the small status line)
    EMBER_JIT_LEVEL=0               (only if a game closes by itself or shows faults it has nowhere else: the careful machine code,
                                     slower, the same games; a game that crashed once is started that way by itself)
  Delete the file to go back to the defaults.
  Faster glow, a trial: on the settings screen choose GLOW and press Right (TRY ANEW), or write the line EMBER_HALO=try. The
  program then finds out at its next start whether this handheld can draw the glow in fewer steps (less work, longer battery).
  That start takes some seconds longer; the row GLOW then says how many steps it is. If the screen stays dark or stands still,
  wait half a minute or switch off and on. Back: GLOW, OLD WAY (or take the line out again).
  Screen dark, or a wrong picture, although you asked for nothing: the line EMBER_HALO=flat draws the plain picture without
  any of the program's own graphics (no glow, no grid).
  While you play: pause (Select+Start), then press Select. That screen sets the loudness, the look, the border and more,
  and keeps them (saves/settings.txt). A line in ember.conf wins over the choice made there.

Does not start?
  Open emberpocket/log.txt on a computer: the last lines say why. Make sure "Ember Pocket.sh" and the folder emberpocket
  are in the same folder, and that the card was not set read-only.

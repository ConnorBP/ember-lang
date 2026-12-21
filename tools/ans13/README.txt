Ember Pocket for the Gaminja ANS13 (and other RK3326 handhelds: R36S, RG351, RGB20S ... with an OLD firmware)
================================================================================================================

What is in this zip
  Ember Pocket.sh          the game (shows in the Ports list)
  Ember Pocket Probe.sh    writes a diagnostics file (probe.txt); RUN IT FIRST
  emberpocket/             the program, the carts (scripts/), saves/, helper files

The program is built against glibc 2.28 (Debian 10), so it starts on old ArkOS/R36S-clone images (glibc 2.28 or newer, needs
SDL2 on the device, which every PortMaster firmware has). C++ runtime is built in.

Install (SD card in a PC)
  1. Open the ROMs partition of the SD card (the one with the "ports" folder; on EmuELEC-style firmware it is /storage/roms).
  2. Unzip so that, inside the ports folder, you get:
         ports/Ember Pocket.sh
         ports/Ember Pocket Probe.sh
         ports/emberpocket/...
     (copy BOTH scripts AND the emberpocket folder; do not put emberpocket inside another folder).
     If the card ALSO has a folder "ports_scripts" next to "ports" (EmuELEC-style: the Ports menu lists ports_scripts and ports holds
     the data folders), copy the two .sh files into ports_scripts as well. emberpocket/ stays in ports/ (the scripts find it there).
  3. Put the card back, start the console, refresh the game list (Start > Game Settings > Update Gamelists / "Update games lists").
  4. Ports > "Ember Pocket Probe", then Ports > "Ember Pocket".
  Over SSH (user ark / root):  unzip -o ember-pocket-ans13.zip -d /roms/ports   (or /storage/roms/ports)

First start (please do it in this order)
  1. Run "Ember Pocket Probe.sh" from the Ports list once. It writes emberpocket/probe.txt (it only reads the system and writes
     that one file). Take the card to a PC and send probe.txt back: it shows the glibc, SDL2, joypad name and GUID, the
     EmulationStation input and Ports-menu settings, and the display facts needed to fix a port.
  2. Then run "Ember Pocket.sh". See "The safety timer" below if the buttons do nothing.
  3. emberpocket/log.txt has the last launch's messages.

Controls
  D-Pad / left stick   move                 A  action / launch          B  back / secondary
  Start                start / pause        Select  select
  SELECT + START held ~0.4 s (24 ticks)   return to the game menu; hold it again IN the menu to quit back to the front end.
  L1 + R1              cycle the screen look (off / crisp / soft / glow)
  The 720x720 screen shows the 160x144 picture at 4x (640x576), centred.

The safety timer (why the game may close by itself in the first 90 seconds)
  The game can only be left with Select+Start (the console has no keyboard). If the pad is not known to the program, that chord does
  not work and you could be locked inside. So until you have left the game once yourself, the launcher stops the game after
  90 seconds and writes "PAD NOT RECOGNISED" into emberpocket/log.txt. What to do:
    - The pad works (you can play): quit yourself once, Select+Start (back to the menu), then Select+Start again in the menu. The
      launcher then creates emberpocket/pad_ok and the timer never runs again. (Or create an empty file named pad_ok there.)
    - The pad does not work: wait for the timer, then run "Ember Pocket Probe.sh" and send probe.txt.
  Change the time, or switch it off, with  EMBER_POCKET_TRIAL_SECS=120  (0 = off)  in emberpocket/ember.conf.

If something does not work
  Black or wrong screen: create/edit emberpocket/ember.conf (plain text; Windows line endings are fine) with the line
         EMBER_POCKET_DISPLAY=off
     (the flat picture without the shader looks; "soft" is the default). If the program cannot start at all, the launcher retries
     once without audio and once more with the flat picture on its own (see log.txt).
  Buttons do nothing / the D-pad is wrong: the pad is probably not recognised as an SDL game controller. The probe shows its
  "SDL GUID" lines and whether the firmware's own gamecontrollerdb.txt knows them. Mappings for the ODROID-GO / R36S driver family are
  shipped in gamecontrollerdb.txt, and the launcher also reads the firmware's own mapping files and an SDL_GAMECONTROLLERCONFIG the
  firmware already set (those win over the shipped ones). For an unknown pad add a line to gamecontrollerdb.txt (format:
  https://github.com/mdqinc/SDL_GameControllerDB). A built-in fallback map in the program itself is planned (docs/ROADMAP.md).
  Last resort (UNTESTED on this firmware): create an empty file emberpocket/use_gptokeyb : the launcher then also starts gptokeyb
  (PortMaster) or, on PortMaster 2.8, oga_controls, whichever it finds, which turn the pad into keyboard keys.
  "Permission denied" at start: the SD card is mounted noexec; the launcher then runs a copy of the program from RAM automatically.
  The Ports menu does not show the game: see step 2 of "Install" (ports_scripts), and send probe.txt: it prints the ports line of
  EmulationStation's es_systems.cfg.

Adding games     copy <game>.ember (and an optional <game>.bmp icon up to 32x32) into emberpocket/scripts/.
Saves            emberpocket/saves/<cart_id>.sav (compatible with the web version).
Settings         emberpocket/ember.conf may set EMBER_POCKET_DISPLAY (off|crisp|soft|glow), EMBER_POCKET_BORDER (handheld|full),
                 EMBER_MARKET_URL (cart market), EMBER_POCKET_TRIAL_SECS (safety timer, 0 = off).

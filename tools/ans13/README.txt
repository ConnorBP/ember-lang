Ember Pocket for the Gaminja ANS13 (and other RK3326 handhelds: R36S, RG351, RGB20S ... with an OLD firmware)
================================================================================================================

What is in this zip
  Ember Pocket.sh          the game (shows in the Ports list)
  Ember Pocket Probe.sh    writes a diagnostics file; run it if something does not work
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
  3. Put the card back, start the console, refresh the game list (Start > Game Settings > Update Gamelists / "Update games lists").
  4. Ports > "Ember Pocket".
  Over SSH (user ark / root):  unzip -o ember-pocket-ans13.zip -d /roms/ports   (or /storage/roms/ports)

Controls
  D-Pad / left stick   move                 A  action / launch          B  back / secondary
  Start                start / pause        Select  select
  SELECT + START held ~0.5 s   return to the game menu; hold it again IN the menu to quit back to the front end.
  L1 + R1              cycle the screen look (off / crisp / soft / glow)
  The 720x720 screen shows the 160x144 picture at 4x (640x576), centred.

If the first start does not work (please read)
  1. Run "Ember Pocket Probe.sh" from the Ports list once. It writes emberpocket/probe.txt (it only reads the system and writes
     that one file). Send probe.txt back: it shows the glibc, SDL2, joypad GUID and display facts needed to fix a port.
  2. emberpocket/log.txt has the last launch's messages.
  Black or wrong screen: create/edit emberpocket/ember.conf (plain text) with the line
         EMBER_POCKET_DISPLAY=off
     (the flat picture without the shader looks; "soft" is the default).
  Buttons do nothing / the D-pad is wrong: the pad is probably not recognised as an SDL game controller. The probe shows its
  "SDL GUID" line. Mappings for the ODROID-GO / R36S driver family are shipped in gamecontrollerdb.txt; for an unknown pad add a
  line there (format: https://github.com/mdqinc/SDL_GameControllerDB). As a last resort create an empty file
  emberpocket/use_gptokeyb : the launcher then also starts gptokeyb (if the firmware has it) with emberpocket.gptk, which turns the
  pad into keyboard keys.
  "Permission denied" at start: the SD card is mounted noexec; the launcher then runs a copy of the program from RAM automatically.

Adding games     copy <game>.ember (and an optional <game>.bmp icon up to 32x32) into emberpocket/scripts/.
Saves            emberpocket/saves/<cart_id>.sav (compatible with the web version).
Settings         emberpocket/ember.conf may set EMBER_POCKET_DISPLAY (off|crisp|soft|glow), EMBER_POCKET_BORDER (handheld|full),
                 EMBER_MARKET_URL (cart market).

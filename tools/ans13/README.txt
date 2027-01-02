Ember Pocket for the Gaminja ANS13 (and other RK3326 handhelds: R36S, RG351, RGB20S ... with an OLD firmware)
================================================================================================================

What is in this zip
  Ember Pocket.sh          the game (shows in the Ports list)
  Ember Pocket Probe.sh    writes a diagnostics file (probe.txt); RUN IT FIRST
  emberpocket/             the program, the carts (scripts/), saves/, helper files (pad_lib.sh, es_restore.sh, ans13_probe.sh ...)

The program is built against glibc 2.28 (Debian 10), so it starts on old ArkOS/R36S-clone images (glibc 2.28 or newer, needs
SDL2 on the device, which every PortMaster firmware has) and on the ANS13's own EmuELEC 4.7 (glibc 2.36, SDL 2.28). C++ runtime is built in.

Install on the ANS13 (EmuELEC 4.7: root, no sudo, ROMs card = /storage/roms)
  The Ports menu lists /storage/roms/ports_scripts/*.sh; the data folders live in /storage/roms/ports/.
  1. Put  Ember Pocket.sh  and  Ember Pocket Probe.sh  into  /storage/roms/ports_scripts/
     and the folder  emberpocket/  into  /storage/roms/ports/   (so that /storage/roms/ports/emberpocket/ember_pocket_native exists).
     The zip made with  tools/package_ans13.sh --layout emuelec  already has exactly that shape: unzip it in /storage/roms.
     Over SSH:  unzip -o ember-pocket-ans13-emuelec.zip -d /storage/roms
  2. Refresh the game list (Start > Game Settings > Update Gamelists).
  3. Ports > "Ember Pocket Probe", then Ports > "Ember Pocket".
  How it starts on EmuELEC: the launcher starts itself as a one-off systemd unit (emberpocket-game) that stops EmulationStation (the
  menu), runs the game, and starts EmulationStation again when the game ends, however it ends (a crash, the safety timer, a kill). So the
  menu is gone while you play and comes back when you quit. It uses the firmware's own gamecontrollerdb.txt, which already maps the
  ANS13's pad ("play_joystick"). Settings: EMBER_POCKET_STOP_ES=0 in ember.conf runs the game directly under EmulationStation instead (NOT
  verified to get the screen). The launcher logs what it found and decided in emberpocket/log.txt.

Install on other firmware (ArkOS, R36S clones, PortMaster)
  1. Open the ROMs partition of the SD card (the one with the "ports" folder).
  2. Unzip the default (flat) zip so that, inside the ports folder, you get:
         ports/Ember Pocket.sh
         ports/Ember Pocket Probe.sh
         ports/emberpocket/...
     (copy BOTH scripts AND the emberpocket folder; do not put emberpocket inside another folder).
     If the card ALSO has a folder "ports_scripts" next to "ports", copy the two .sh files into ports_scripts as well; emberpocket/ stays
     in ports/ (the scripts find it there).
  3. Put the card back, refresh the game list, then Ports > "Ember Pocket Probe", then Ports > "Ember Pocket".
  Over SSH (user ark / root):  unzip -o ember-pocket-ans13.zip -d /roms/ports   (or /storage/roms/ports)

First start (please do it in this order)
  1. Run "Ember Pocket Probe.sh" from the Ports list once. It writes emberpocket/probe.txt (it only reads the system and writes
     that one file). Take the card to a PC and send probe.txt back: it shows the glibc, SDL2, joypad name and GUID, whether the safety
     timer would arm, the EmulationStation input and Ports-menu settings, and the display facts needed to fix a port.
  2. Then run "Ember Pocket.sh". If the game closes by itself within 90 seconds, see "The safety timer" below.

Controls (carts with sticks, plan_CONSOLE_STICKS)
  Both analog sticks and the buttons X, Y, L1, R1, L2, R2 reach the carts (stick(n, axis), buttons 8..13). The left stick also still drives
  the D-pad. L1 + R1 pressed together (within 6 ticks) cycle the screen look and neither shoulder reaches the cart until both are released.
  The game prints a line "PAD name=... path=controller|raw-ans13|raw-generic dz=..." at start (log.txt). A line EMBER_POCKET_PAD_LOG=1 in
  emberpocket/ember.conf prints the raw axes once a second, and EMBER_POCKET_STICK_DEADZONE=N (raw, 0..32766, default 4096) changes the deadzone.

The safety timer (why the game may close by itself in the first 90 seconds, but only on a pad SDL does not know)
  The game can only be left with Select+Start (the console has no keyboard). If the pad is not known to SDL, that chord does not work
  and you could be locked inside. So the launcher looks at the connected joysticks (from /proc/bus/input/devices) and checks whether the
  mappings the game gets (the firmware's gamecontrollerdb.txt, the shipped one, PortMaster's) name them. The ANS13's pad is mapped, so on
  the ANS13 the timer does NOT arm and nothing below applies. Only when no connected joystick is mapped, the launcher stops the game
  after 90 seconds (within the first 90 seconds of every start, until you have left the game once yourself) and writes "PAD NOT
  RECOGNISED" into emberpocket/log.txt. What to do then:
    - The pad works (you can play): quit yourself once, Select+Start (back to the menu), then Select+Start again in the menu. The
      launcher then creates emberpocket/pad_ok and the timer never runs again. (Or create an empty file named pad_ok there.)
    - The pad does not work: wait for the timer, then run "Ember Pocket Probe.sh" and send probe.txt.
  Change the time, or switch it off, with  EMBER_POCKET_TRIAL_SECS=120  (0 = off)  in emberpocket/ember.conf.

The glow of the screen (optional)
  The ANS13 draws it in the fastest way already (settings screen: GLOW DRAWN IN 1 STEP). On another handheld choose GLOW there and press
  Right (TRY ANEW), or write the line EMBER_HALO=try into emberpocket/ember.conf: the program finds out at its next start whether it can,
  too. That start takes some seconds longer. If the screen stays dark or stands still, wait half a minute or switch off and on. Back:
  GLOW, OLD WAY (or take the line out again).

If something does not work
  Black or wrong screen: create/edit emberpocket/ember.conf (plain text; Windows line endings and a BOM are fine) with the line
         EMBER_POCKET_DISPLAY=off        (or EMBER_HALO=flat, which keeps your look for later)
     (the flat picture without the shader looks; "soft" is the default). If the program cannot start at all, the launcher retries
     once without audio and once more with the flat picture on its own (see log.txt).
  Buttons do nothing / the D-pad is wrong: the pad is probably not recognised as an SDL game controller. The probe shows its
  "SDL GUID" lines and whether the firmware's own gamecontrollerdb.txt knows them. Mappings for the ODROID-GO / R36S driver family are
  shipped in gamecontrollerdb.txt, and the launcher also reads the firmware's own mapping files and an SDL_GAMECONTROLLERCONFIG the
  firmware already set (those win over the shipped ones). Only Linux lines are used and the whole list is capped at 120 KB (a 470 KB
  list from PortMaster is cut; log.txt says how much). For an unknown pad add a line to gamecontrollerdb.txt (format:
  https://github.com/mdqinc/SDL_GameControllerDB). A built-in fallback map in the program itself is planned (docs/ROADMAP.md).
  Last resort (UNTESTED on this firmware): create an empty file emberpocket/use_gptokeyb : the launcher then also starts gptokeyb
  (PortMaster, or /usr/bin/gptokeyb on EmuELEC) or, on PortMaster 2.8, oga_controls, whichever it finds, which turn the pad into keyboard keys.
  "Permission denied" at start: the SD card is mounted noexec; the launcher then runs a copy of the program from RAM automatically.
  The Ports menu does not show the game: see step 2 of "Install" (ports_scripts), and send probe.txt: it prints the ports line of
  EmulationStation's es_systems.cfg.

Licenses         THIRD_PARTY_NOTICES.txt (the synth's compressor and wavetables derive from Chromium; BSD licence).
Adding games     copy <game>.ember (and an optional <game>.bmp icon up to 32x32) into emberpocket/scripts/.
Saves            beside the games in emberpocket/scripts/: <game>.epsav, and for the block games <game>.epw* and <game>.epr* files. The built-in games' saves lie in emberpocket/saves/builtin/. Keep both folders when you replace or back up.
Settings         While you play: pause (Select+Start), then press Select: loudness, look, border and more, kept in saves/settings.txt.
                 A line in ember.conf wins over the choice made there. emberpocket/ember.conf may set EMBER_POCKET_DISPLAY (off|crisp|soft|glow), EMBER_POCKET_BORDER (handheld|full),
                 EMBER_POCKET_STATUS (on|off: the status bar above the picture with the time, Wi-Fi and battery; default on),
                 EMBER_POCKET_CLOCK (12|24: the bar's clock; default 24, or 12 when EmulationStation's 12-hour setting is on),
                 EMBER_JIT_LEVEL (0|1|2: how the machine code of the games is written; 0 is the careful way, slower, for a game that closes
                 by itself or shows faults it has nowhere else; a game that crashed once is started that way by itself),
                 EMBER_MARKET_URL (cart market), EMBER_POCKET_TRIAL_SECS (safety timer, 0 = off),
                 EMBER_POCKET_STOP_ES (auto|0|1: stop EmulationStation while the game runs; default auto = on EmuELEC only).
                 EMBER_POCKET_EARLY_START (1|0: on EmuELEC the program starts first, loads and compiles the game while the menu lets go of
                 the screen, and opens the display when the launcher says so or after 3 s; default 1; 0 = stop the menu first, as before).
                 A script of your own that stops the menu and then starts the program can do the same: make a pipe (mkfifo P; exec 7<>P),
                 start `ember_pocket_native ... --display-gate P` in the background, then `systemctl stop emustation`, wait until no process
                 holds /dev/dri, and write a word (echo go >&7); without a word the program opens the display after 3 s (--display-gate-ms).

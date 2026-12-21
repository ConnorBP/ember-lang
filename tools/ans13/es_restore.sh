#!/bin/bash
# emberpocket/es_restore.sh - brings EmulationStation (the Ports menu) back. Run by systemd as ExecStopPost of the transient unit
# that "Ember Pocket.sh" starts on EmuELEC, so it also runs when the launcher itself was killed or crashed. Safe to run any number of times.
# EmuELEC's emustation.service has ConditionPathExists=/var/lock/start.games: without that file "systemctl start" does nothing silently.
LOCK="${EMBER_POCKET_START_GAMES_LOCK:-/var/lock/start.games}"   # (overridable for the tests only)
[ -e "$LOCK" ] || : > "$LOCK" 2>/dev/null
exec systemctl --no-block start emustation

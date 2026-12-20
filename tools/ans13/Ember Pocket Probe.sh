#!/bin/bash
# Ember Pocket Probe - writes emberpocket/probe.txt (read-only system facts for the ANS13 port). Touches nothing else.
SELF="${BASH_SOURCE[0]:-$0}"
HERE="$(cd "$(dirname "$SELF")" 2>/dev/null && pwd)"
if [ -f "$HERE/emberpocket/ans13_probe.sh" ]; then
  exec bash "$HERE/emberpocket/ans13_probe.sh"
fi
for d in /roms/ports /roms2/ports /storage/roms/ports; do
  [ -f "$d/emberpocket/ans13_probe.sh" ] && exec bash "$d/emberpocket/ans13_probe.sh"
done
echo "Ember Pocket Probe: emberpocket/ans13_probe.sh not found next to '$SELF'"
sleep 5
exit 1

#!/bin/sh
# Block-game textures and light: timing on the ANS13, on the JIT. Reads carts_tl.txt (cart, ticks) and expected_tl.txt.
# Nothing outside this folder is touched and nothing is deleted. About 8 minutes. Results: r3.log, and OK or BAD lines at its end.
D=${D:-/storage/roms/ports/blocktex}; cd "$D" || exit 1
S=$(mktemp -d /tmp/btS.XXXXXX)
{ date; uname -a; cat /proc/loadavg
  cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq
  pidof ember_pocket_native_jit emulationstation; md5sum console_run_tl; } > env_r3.txt 2>&1
R=${R:-./console_run_tl}
{
# the pictures first: three frames of every cart must be the host's, light plane included
while read -r C N; do
  $R "scripts/$C.ember" --backend jit --ticks 140 --dump 17,110,140 --out "$S" --quiet 2>&1 | grep -E '^dump|^display|backend|TRAP' | sed "s/^/$C /"
done < carts_tl.txt
# then the times, the carts taking turns, so that whatever else runs hits all of them alike
for r in ${ROUNDS:-1 2 3 4 5}; do
  while read -r C N; do
    echo "== $C run $r load $(cut -d' ' -f1 /proc/loadavg)"
    $R "scripts/$C.ember" --backend jit --timing --ticks "$N" --quiet 2>&1 | grep -E 'TIMING |ticks=|TRAP|backend: i'
  done < carts_tl.txt
done
} > r3.log 2>&1
grep -E ' dump | display ' r3.log | sort > got_r3.txt
if cmp -s got_r3.txt expected_tl.txt; then echo "OK all frames are the host's" >> r3.log; else echo "BAD frames differ: compare got_r3.txt with expected_tl.txt" >> r3.log; fi
tail -1 r3.log

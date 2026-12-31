#!/usr/bin/env bash
# test_console_run_watch.sh CONSOLE_RUN REPO - console_run --watch with lists and maps (plan_MAP_STRING_KEYS.md section 4).
set -u
BIN="${1:?usage: $0 CONSOLE_RUN REPO}"; REPO="${2:?usage: $0 CONSOLE_RUN REPO}"
RUNNER_ARGS=()
[ -n "${EMBER_RUNNER:-}" ] && read -r -a RUNNER_ARGS <<< "$EMBER_RUNNER"
run() { ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" "$@"; }
fail=0
ok() { echo "ok:   $1"; }
bad() { echo "FAIL: $1"; fail=1; }
CART="$REPO/console/tests/fixtures/watch_containers.ember"
# the line of the last watched tick
line="$(run "$CART" --ticks 3 --watch 'nums,dots,stock,ages,many,nums[2],nums[99],stock[7],stock[9],ages[Romi],ages[Nobody],dots[1]' --watch-every 3 2>&1 | grep '^watch t3 ' | tail -1)"
want='watch t3 nums=5[0,11,22,33,44] dots=5 stock=3{0:0,7:1,14:2} ages=1{"Romi":7} many=12[0,1,2,3,4,5,6,7..] nums[2]=22 nums[99]=none stock[7]=1 stock[9]=none ages[Romi]=7 ages[Nobody]=none dots[1]=none'
[ "$line" = "$want" ] && ok "lists and maps print their length and first entries; an entry by index or key" || bad "watch line: $line"
# before the first tick the lists are empty
line0="$(run "$CART" --ticks 1 --watch 'nums,stock,ages,nums[0]' --watch-every 1 2>&1 | grep '^watch t0 ' | head -1)"
[ -z "$line0" ] && line0="$(run "$CART" --ticks 1 --watch 'nums,stock,ages,nums[0]' --watch-every 1 2>&1 | grep '^watch t' | head -1)"
case "$line0" in *"nums=5["*) ok "after tick 1 the entries are there" ;; *) bad "tick 1 line: $line0" ;; esac
# a bounded list (`T[..N]`) prints like a growable one: its length, its first elements, an element by its index
line3="$(run "$CART" --ticks 2 --watch 'note,note[1],note[5]' --watch-every 2 2>&1 | grep '^watch t2 ' | tail -1)"
[ "$line3" = "watch t2 note=2[72,73] note[1]=73 note[5]=none" ] && ok "a bounded list prints its length and elements" || bad "bounded list line: $line3"
# a map of texts prints key:value with escaped blanks and long values trimmed
line4="$(run "$CART" --ticks 2 --watch 'says,says[MIRA],says[NONE]' --watch-every 2 2>&1 | grep '^watch t2 ' | tail -1)"
want4='watch t2 says=2{"MIRA":"hello\x20world","OSK":"a\x20very\x20long\x20message\x20..."} says[MIRA]="hello\x20world" says[NONE]=none'
[ "$line4" = "$want4" ] && ok "a map of texts prints quoted values (long values trimmed)" || bad "says line: $line4"
# an empty map prints 0{} and a map of floats prints formatted float values
line5="$(run "$CART" --ticks 2 --watch 'empty_map,weights,weights[2]' --watch-every 2 2>&1 | grep '^watch t2 ' | tail -1)"
[ "$line5" = "watch t2 empty_map=0{} weights=1{2:1.5} weights[2]=1.5" ] && ok "empty map and float map values print cleanly" || bad "empty/float map line: $line5"
# a scalar and an array global still print as before, and a name that is nothing is ?
line2="$(run "$CART" --ticks 2 --watch 'done,nothing' --watch-every 2 2>&1 | grep '^watch t2 ' | tail -1)"
[ "$line2" = "watch t2 done=1 nothing=?" ] && ok "scalars are as before, an unknown name is ?" || bad "scalar line: $line2"
# xs[i] out of range names the list and its length: the same text on the interpreter and on the JIT at every level; an array keeps the plain text
IDX="$REPO/console/tests/fixtures/index_message.ember"
for be in "--backend interp" "--backend jit --jit-level 0" "--backend jit --jit-level 1" "--backend jit --jit-level 2"; do
  g="$(run "$IDX" --ticks 3 $be --input none 2>&1 | grep '^TRAP' | head -1 | sed 's/.*@on_tick: //')"
  [ "$g" = "bounds check: index 10 is outside the list 'nums' (7 elements)" ] && ok "growable list names itself ($be)" || bad "list message ($be): $g"
  g="$(run "$IDX" --ticks 3 $be --input 1:2 2>&1 | grep '^TRAP' | head -1 | sed 's/.*@on_tick: //')"
  [ "$g" = "bounds check: index 10 is outside the list 'lv.walls' (1 element)" ] && ok "bounded list of a struct names itself ($be)" || bad "bounded list message ($be): $g"
  g="$(run "$IDX" --ticks 3 $be --input 1:1 2>&1 | grep '^TRAP' | head -1 | sed 's/.*@on_tick: //')"
  [ "$g" = "bounds check: index out of range" ] && ok "an array keeps the plain text ($be)" || bad "array message ($be): $g"
  # pool[f()] one past the end: never the numbers of the view it is checked on ("index 0 is outside the list 'pool' (0 elements)")
  g="$(run "$REPO/console/tests/fixtures/index_call_message.ember" --ticks 3 $be --input none 2>&1 | grep '^TRAP' | head -1 | sed 's/.*@on_tick: //')"
  [ "$g" = "bounds check: index out of range" ] && ok "an index that calls a function keeps the plain text ($be)" || bad "index call message ($be): $g"
done
[ $fail = 0 ] && echo "console_run_watch: ok"
exit $fail

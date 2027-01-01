#!/bin/sh
# run_list_safety.sh BUILD_DIR - the memory safety test of growable lists (docs/planning/plan_TYPED_CONTAINERS.md 9.3).
#
# Every program of this folder runs with every block of every list ending at an unreadable page and a freed block unreadable for good
# (EMBER_LIST_GUARD=1), on the ThinIR interpreter and on the native JIT, with the passes off and on, and through ember_cli. A wrong access
# on any back end kills the process; death by a signal is a failure.
#
# Controls, which must fail: the same corpus with the store built with one fault at a time (backend_conf_runner_lf: EMBER_LIST_FAULT=n)
#   1 growth frees the old block   2 a block is made for half its capacity   3 the push that fills a block publishes one length too many
#   4 insert moves one element too many   (maps: 1, 2 and 3 must also kill a map program; 7, 8 and 9 are caught by list_model and list_store_test)
# Every fault must kill at least one program on the interpreter and on the JIT separately.
build=$1
here=$(cd "$(dirname "$0")" && pwd)
[ -n "$build" ] || { echo "usage: run_list_safety.sh BUILD_DIR"; exit 2; }
fail=0
run() { "$@" >/dev/null 2>&1; }   # a command's exit status only
for f in "$here"/h_*.ember; do
  for ps in none default; do
    for be in --no-jit --no-interp; do
      EMBER_LIST_GUARD=1 "$build/backend_conf_runner" --passes $ps $be "$f" >/dev/null 2>&1
      rc=$?
      if [ $rc -ne 0 ]; then echo "FAIL: $(basename "$f") $be --passes $ps exited $rc (a signal is 128 and up)"; fail=1; fi
    done
  done
  # ember_cli's exit status is the program's result (and 70 and up for traps): only the signals SIGABRT, SIGFPE, SIGBUS and SIGSEGV are failures
  EMBER_LIST_GUARD=1 "$build/ember_cli" run "$f" >/dev/null 2>&1
  rc=$?
  case $rc in 134|136|138|139) echo "FAIL: ember_cli on $(basename "$f") was killed (exit $rc)"; fail=1 ;; esac
done
[ $fail = 0 ] && echo "ok: $(ls "$here"/h_*.ember | wc -l) hostile programs ran under guard pages on the interpreter and the JIT"
if [ -x "$build/backend_conf_runner_lf" ]; then
  for fault in 1 2 3 4; do
    for be in --no-jit --no-interp; do
      killed=0
      for f in "$here"/h_*.ember; do
        EMBER_LIST_GUARD=1 EMBER_LIST_FAULT=$fault "$build/backend_conf_runner_lf" --passes default $be "$f" >/dev/null 2>&1
        [ $? -ne 0 ] && killed=$((killed + 1))
      done
      if [ $killed -eq 0 ]; then echo "FAIL: fault $fault survived on $be"; fail=1; else echo "ok: fault $fault killed $killed program(s) on $be"; fi
    done
  done
  # the faults 2 and 3 must also kill a MAP program on each back end (the map half of the store has its own blocks: values, keys and index table)
  # (fault 1, an old block freed, cannot be seen by a map program: a script holds no view of a map, and a pair read before a native
  # that moves blocks is never used after it. list_store_test reads a map's old blocks after growth instead.)
  for fault in 2 3; do
    for be in --no-jit --no-interp; do
      killed=0
      for f in "$here"/h_map_*.ember; do
        EMBER_LIST_GUARD=1 EMBER_LIST_FAULT=$fault "$build/backend_conf_runner_lf" --passes default $be "$f" >/dev/null 2>&1
        [ $? -ne 0 ] && killed=$((killed + 1))
      done
      if [ $killed -eq 0 ]; then echo "FAIL: fault $fault survived the map programs on $be"; fail=1; else echo "ok: fault $fault killed $killed map program(s) on $be"; fi
    done
  done
else
  echo "no backend_conf_runner_lf: the controls were not run"; [ -n "$LIST_SAFETY_NEED_CONTROLS" ] && fail=1
fi

# the same for the maps with words as keys (h_text_*): a key held across growth, removal, clear and moves; blocks that are exactly full. All three
# faults must kill a text map program on each back end; fault 1 (the old block is freed at once) can be seen here, because a held key
# is a view into the letters.
if [ -x "$build/backend_conf_runner_lf" ]; then
  for fault in 1 2 3; do
    for be in --no-jit --no-interp; do
      killed=0
      for f in "$here"/h_text_*.ember; do
        EMBER_LIST_GUARD=1 EMBER_LIST_FAULT=$fault "$build/backend_conf_runner_lf" --passes default $be "$f" >/dev/null 2>&1
        [ $? -ne 0 ] && killed=$((killed + 1))
      done
      if [ $killed -eq 0 ]; then echo "FAIL: fault $fault survived the text map programs on $be"; fail=1; else echo "ok: fault $fault killed $killed text map program(s) on $be"; fi
    done
  done
fi

# maps with words as VALUES (h_textval_*): a text held across a rewrite, a remove, a clear, growth and moves; a copy of a map into itself; a text
# rewritten 100,000 times. Faults 1 to 3 (old block freed, half block, no second block) must kill one on each back end. The faults of the values
# themselves must change what a program does: 17 (the letters of a replaced or removed value never count as free: the memory grows), 18 (the
# value entries are left behind when the letters move), 19 (a value that fits is written over the old letters, so a text read before changes),
# 20 (a text that lies in the second block is not copied aside before the letters move into it).
if [ -x "$build/backend_conf_runner_lf" ]; then
  for fault in 1 2 3; do
    for be in --no-jit --no-interp; do
      killed=0
      for f in "$here"/h_textval_*.ember; do
        EMBER_LIST_GUARD=1 EMBER_LIST_FAULT=$fault "$build/backend_conf_runner_lf" --passes default $be "$f" >/dev/null 2>&1
        [ $? -ne 0 ] && killed=$((killed + 1))
      done
      if [ $killed -eq 0 ]; then echo "FAIL: fault $fault survived the text value programs on $be"; fail=1; else echo "ok: fault $fault killed $killed text value program(s) on $be"; fi
    done
  done
  for fault in 17 18 19 20; do
    for be in --no-jit --no-interp; do
      changed=0
      for f in "$here"/h_textval_*.ember; do
        a=$(EMBER_LIST_GUARD=1 "$build/backend_conf_runner_lf" --passes default $be "$f" 2>&1)
        b=$(EMBER_LIST_GUARD=1 EMBER_LIST_FAULT=$fault "$build/backend_conf_runner_lf" --passes default $be "$f" 2>&1)
        [ "$a" != "$b" ] && changed=$((changed + 1))
      done
      if [ $changed -eq 0 ]; then echo "FAIL: store fault $fault of the text values survived on $be"; fail=1; else echo "ok: store fault $fault changed $changed text value program(s) on $be"; fi
    done
  done
fi
for be in --no-jit --no-interp; do
  out=$("$build/backend_conf_runner" --passes default $be "$here/h_textval_eval_order.ember" 2>&1)
  case "$out" in *"RESULT 0x000000000000004d "*) ;; *) echo "FAIL: h_textval_eval_order.ember $be expected 77, got: $out"; fail=1 ;; esac
  out=$(EMBER_LIST_GUARD=1 "$build/backend_conf_runner" --passes default $be "$here/h_textval_spare_aside.ember" 2>&1)
  case "$out" in *"RESULT 0x000000000000004d "*) ;; *) echo "FAIL: h_textval_spare_aside.ember $be expected 77, got: $out"; fail=1 ;; esac
done
[ $fail = 0 ] && echo "ok: h_textval_eval_order and h_textval_spare_aside returned 77 on the interpreter and the JIT"

# keys chosen to collide cost what they take: the budget ends the call (fault 7, probes not charged, must let it run to the end).
# budget_map_collide: 30,000 colliding keys put in. budget_map_rebuild: removes among 1,500 colliding keys (each rebuilds the index table).
# budget_text_collide: 10,000 texts with one 64-bit hash. budget_text_long: 1,400,000 lookups of a 255-byte key.
for prog in budget_map_collide budget_map_rebuild budget_text_collide budget_text_long; do
  fault=7; case $prog in budget_text_*) fault=11 ;; esac   # 7: probes not charged; 11: the work of texts (hashing, comparing, storing) not charged
  for be in --no-jit --no-interp; do
    out=$("$build/backend_conf_runner" --passes default $be "$here/$prog.ember" 2>&1)
    case "$out" in *"TRAP budget exceeded"*) echo "ok: $prog ends with budget exceeded on $be" ;; *) echo "FAIL: $prog was not stopped by the budget on $be: $out"; fail=1 ;; esac
    if [ -x "$build/backend_conf_runner_lf" ]; then
      out=$(EMBER_LIST_FAULT=$fault "$build/backend_conf_runner_lf" --passes default $be "$here/$prog.ember" 2>&1)
      case "$out" in *"RESULT 0x"*) echo "ok: fault $fault lets $prog run to the end on $be" ;; *) echo "FAIL: fault $fault survived unseen in $prog on $be: $out"; fail=1 ;; esac
    fi
  done
done

# statement scopes (thin_lower.cpp: the temporaries of a walk, push, put or copy are reused by the next statement, never by what runs in its body).
# The programs tests/lang/valid_scope_*.ember return a known number; each must give it on the interpreter and the JIT with the scopes sharing bytes
# (passes off: with a pass manager the lowering does not share), and EMBER_LOWER_FAULT=1 (a nested scope may take the slots its parent still holds)
# must change the result of at least one of them on each back end.
lang="$here/../lang"
for be in --no-jit --no-interp; do
  changed=0
  for f in "$lang"/valid_scope_*.ember; do
    want=$(sed -n 's|^// expect: *\([0-9][0-9]*\).*|\1|p' "$f" | head -1)
    out=$("$build/backend_conf_runner" --passes none $be "$f" 2>&1)
    case "$out" in *COMPILE-ERROR*) continue ;; esac   # a program the conformance front end does not know (coroutines)
    case "$out" in *"RESULT $(printf '0x%016x' "$want") "*) ;; *) echo "FAIL: $(basename "$f") $be: expected $want, got: $out"; fail=1 ;; esac
    out2=$(EMBER_LOWER_FAULT=1 "$build/backend_conf_runner" --passes none $be "$f" 2>&1)
    [ "$out" != "$out2" ] && changed=$((changed + 1))
  done
  if [ $changed -eq 0 ]; then echo "FAIL: lowering fault 1 (a nested scope takes its parent's slots) survived on $be"; fail=1; else echo "ok: lowering fault 1 changed $changed scope program(s) on $be"; fi
done

# a list program is never written to a .em file (a .em module owns no list memory, a loader offers no list natives)
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk em_tmp run_list_safety
if "$build/ember_cli" emit-em "$here/h_grow_view.ember" "$em_tmp/x.em" >/dev/null 2>&1; then
    echo "FAIL: emit-em wrote a .em file for a program with a growable list"; fail=1
fi
[ -e "$em_tmp/x.em" ] && { echo "FAIL: a .em file was left behind"; fail=1; }
if "$build/ember_cli" emit-em "$here/h_map_missing.ember" "$em_tmp/y.em" >/dev/null 2>&1; then
    echo "FAIL: emit-em wrote a .em file for a program with a map"; fail=1
fi
[ -e "$em_tmp/y.em" ] && { echo "FAIL: a .em file was left behind (map)"; fail=1; }
[ $fail -eq 0 ] && echo "ok: emit-em refuses a growable list and a map"
exit $fail

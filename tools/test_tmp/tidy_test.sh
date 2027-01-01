#!/bin/sh
# Test of tidy.sh (run by bash and by sh): a scratch folder with links to a folder outside it is taken away
# without touching the outside folder; "/", an empty path, the home folder and anything not directly under the
# temp directory are refused; a passing script removes its folder, a failing one and EMBER_KEEP_TMP=1 keep it.
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$HERE/tidy.sh"
fails=0
check() { if ! eval "$2"; then echo "FAIL $1"; fails=$((fails+1)); fi; }

tidy_mk OUT tidy_sh_outside
echo keep > "$OUT/precious.txt"; mkdir "$OUT/sub"; echo keep > "$OUT/sub/deep.txt"

fixture() { # $1 = folder
    echo a > "$1/a.txt"; mkdir -p "$1/d/e"; echo f > "$1/d/e/f.txt"
    ln -s "$OUT" "$1/link_to_dir"; ln -s "$OUT/precious.txt" "$1/d/link_to_file"; ln -s /nonexistent/nowhere "$1/dangling"
    mkdir "$1/ro"; echo x > "$1/ro/x"; chmod 500 "$1/ro"
    echo odd > "$1/with space and 'quote"; echo dots > "$1/.hidden"; echo dots2 > "$1/..twodots"; mkdir "$1/.hdir"; echo h > "$1/.hdir/f"
    printf x > "$1/new
line"
}

check "empty refused" '[ -n "$(tidy_refusal "")" ]'
check "/ refused" '[ -n "$(tidy_refusal /)" ]'
check "home refused" '[ -n "$(tidy_refusal "$HOME")" ]'
check "the temp directory itself refused" '[ -n "$(tidy_refusal "$(_tidy_root)")" ]'
check "remove of / and empty does nothing" '! tidy_remove / 2>/dev/null && ! tidy_remove "" 2>/dev/null && [ -d /etc ]'
check "remove of home does nothing" '! tidy_remove "$HOME" 2>/dev/null && [ -d "$HOME" ]'
tidy_mk NEST tidy_sh_nested; mkdir "$NEST/inner"
check "a folder one level deeper refused" '[ -n "$(tidy_refusal "$NEST/inner")" ]'
check "a path with .. refused" '[ -n "$(tidy_refusal "$NEST/../$(basename "$NEST")/inner")" ]'
ln -s "$OUT" "$(_tidy_root)/tidy_sh_lnk.$$"
check "a link directly under the temp directory refused" '[ -n "$(tidy_refusal "$(_tidy_root)/tidy_sh_lnk.$$")" ]'
rm -f "$(_tidy_root)/tidy_sh_lnk.$$"

tidy_mk SC tidy_sh_scratch; fixture "$SC"
check "remove works on the fixture" 'tidy_remove "$SC"'
check "the scratch folder is gone" '[ ! -e "$SC" ]'
check "the folder behind the links is untouched" '[ -f "$OUT/precious.txt" ] && [ -f "$OUT/sub/deep.txt" ]'

# control: a remover that follows links (the wrong way) empties the folder behind a link
tidy_mk WOUT tidy_sh_wrong_out; echo x > "$WOUT/precious.txt"
tidy_mk WSC tidy_sh_wrong_scratch; ln -s "$WOUT" "$WSC/link_to_dir"
wrong_remove() { for _w in "$1"/*; do if [ -d "$_w" ]; then wrong_remove "$_w"; rmdir "$_w" 2>/dev/null; else rm -f "$_w"; fi; done; }
wrong_remove "$WSC"
check "control: a link-following remover is caught by this fixture" '[ ! -e "$WOUT/precious.txt" ]'

# children: a pass removes, a failure keeps, EMBER_KEEP_TMP keeps
child() { # $1 = extra shell text, rest = env
    _x="$1"; shift
    env "$@" sh -c '. "$1/tidy.sh"; tidy_mk D tidy_sh_child; echo x > "$D/f"; echo "DIR $D"; '"$_x" _ "$HERE"
}
out="$(child 'exit 0' EMBER_KEEP_TMP= 2>&1)"; d="$(printf '%s\n' "$out" | sed -n 's/^DIR //p')"
check "a passing child leaves nothing" '[ -n "$d" ] && [ ! -e "$d" ]'
out="$(child 'exit 3' EMBER_KEEP_TMP= 2>&1)"; d="$(printf '%s\n' "$out" | sed -n 's/^DIR //p')"
check "a failing child keeps its folder and prints the path" '[ -d "$d" ] && printf "%s\n" "$out" | grep -q "kept scratch folder: $d"'
TIDY_DIRS="${TIDY_DIRS}${d}
"
out="$(child 'exit 77' EMBER_KEEP_TMP= 2>&1)"; d="$(printf '%s\n' "$out" | sed -n 's/^DIR //p')"
check "a skipped child (77) leaves nothing" '[ -n "$d" ] && [ ! -e "$d" ]'
out="$(child 'exit 0' EMBER_KEEP_TMP=1 2>&1)"; d="$(printf '%s\n' "$out" | sed -n 's/^DIR //p')"
check "EMBER_KEEP_TMP=1 keeps the folder of a passing child" '[ -d "$d" ] && printf "%s\n" "$out" | grep -q "kept scratch folder: $d"'
TIDY_DIRS="${TIDY_DIRS}${d}
"
# a child with a trap of its own: its function runs, then the folder goes
out="$(env EMBER_KEEP_TMP= sh -c '. "$1/tidy.sh"; mine() { echo "MINE RAN"; }; tidy_mk D tidy_sh_child; echo "DIR $D"; tidy_trap mine; exit 0' _ "$HERE" 2>&1)"; d="$(printf '%s\n' "$out" | sed -n 's/^DIR //p')"
check "a child's own trap runs and the folder still goes" 'printf "%s\n" "$out" | grep -q "MINE RAN" && [ -n "$d" ] && [ ! -e "$d" ]'

if [ "$fails" = 0 ]; then echo "tidy_test.sh PASS"; fi
tidy_done "$fails"
exit "$fails"

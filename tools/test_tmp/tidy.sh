# Scratch folders for shell tests that take away what they made when they pass. Source it (bash, dash and busybox sh all do):
#
#   . "$(cd "$(dirname "$0")" && pwd)/../../tools/test_tmp/tidy.sh"     # path from the script to this file
#   tidy_mk T ember_my_test                                             # T is a new folder directly under the temp directory
#
# When the script ends with exit status 0 every folder made here is emptied (files and links
# are unlinked by name, a link is never followed, folders are taken out bottom up) and
# removed. On a failure, or with EMBER_KEEP_TMP=1, the folder is kept and its path printed.
# Only a folder this script made with a unique name, directly under the temp directory,
# is ever touched. A script that needs an EXIT trap of its own (to stop a server, say) writes
# `tidy_trap my_cleanup` instead of `trap my_cleanup EXIT`: my_cleanup runs first, then the folders go.
# A script that leaves with status 77 (skipped) has made nothing worth keeping: that counts as a pass.

TIDY_DIRS=""          # the folders made here, one to a line
TIDY_USER_CLEANUP=""
TIDY_TRAP_SET=0

_tidy_root() { ( cd -P "${TMPDIR:-/tmp}" 2>/dev/null && pwd -P ); }

# prints the reason a folder must not be removed, nothing when it may be
tidy_refusal() {
    local _d _root _abs _parent
    _d="$1"
    [ -n "$_d" ] || { echo "empty path"; return; }
    case "$_d" in *"
"*) echo "bad path"; return;; esac
    _root="$(_tidy_root)" || { echo "no temp directory"; return; }
    [ "$_d" = "/" ] && { echo "the root of the file system"; return; }
    [ -n "${HOME:-}" ] && [ "${_d%/}" = "${HOME%/}" ] && { echo "the home folder"; return; }
    [ -L "$_d" ] && { echo "a link"; return; }
    [ -d "$_d" ] || { echo "not a folder"; return; }
    _abs="$(cd -P "$_d" 2>/dev/null && pwd -P)" || { echo "not reachable"; return; }
    [ "$_abs" = "/" ] && { echo "the root of the file system"; return; }
    [ -n "${HOME:-}" ] && [ "$_abs" = "$(cd -P "$HOME" 2>/dev/null && pwd -P)" ] && { echo "the home folder"; return; }
    _parent="$(cd -P "$(dirname "$_d")" 2>/dev/null && pwd -P)"
    [ "$_parent" = "$_root" ] || { echo "not directly under the temporary directory ($_root)"; return; }
    [ "$_abs" != "$_root" ] || { echo "the temporary directory itself"; return; }
}

# _tidy_walk DIR: takes away what is in DIR (never follows a link), folder by folder, deepest first. Prints nothing.
_tidy_walk() {
    local _e
    chmod u+rwx "$1" 2>/dev/null
    for _e in "$1"/* "$1"/.[!.]* "$1"/..?*; do
        if [ -L "$_e" ]; then rm -f -- "$_e"
        elif [ -d "$_e" ]; then _tidy_walk "$_e"; rmdir -- "$_e" 2>/dev/null
        elif [ -e "$_e" ]; then rm -f -- "$_e"
        fi
    done
}

# tidy_remove DIR: empties and removes a folder this script made; refuses anything unsafe (status 1).
tidy_remove() {
    local _dd _why
    _dd="$1"
    [ -z "$_dd" ] || [ -e "$_dd" ] || [ -L "$_dd" ] || return 0   # already gone
    _why="$(tidy_refusal "$_dd")"
    if [ -n "$_why" ]; then echo "tidy: not removing '$_dd': $_why" >&2; return 1; fi
    _tidy_walk "$_dd"
    rmdir -- "$_dd" 2>/dev/null
}

# tidy_mk VAR [PREFIX]: VAR gets the path of a new unique folder directly under the temp directory.
tidy_mk() {
    local _v _p _root _new
    _v="$1"; _p="${2:-test}"
    _root="$(_tidy_root)" || return 1
    _new="$(mktemp -d "$_root/${_p}.XXXXXX")" || return 1
    TIDY_DIRS="${TIDY_DIRS}${_new}
"
    eval "$_v=\$_new"
    if [ "$TIDY_TRAP_SET" = 0 ]; then tidy_trap; fi
}

# tidy_trap [FUNCTION]: the EXIT trap of the script: runs FUNCTION (if given), then tidy_done with the script's status.
tidy_trap() { TIDY_USER_CLEANUP="${1:-}"; TIDY_TRAP_SET=1; trap '_tidy_exit $?' EXIT; }
_tidy_exit() { local _rc="$1"; if [ -n "${TIDY_USER_CLEANUP:-}" ]; then "$TIDY_USER_CLEANUP" || true; fi; tidy_done "$_rc"; }

# tidy_done [STATUS]: removes the folders when STATUS (default: 0, or 77 = skipped) is 0 and EMBER_KEEP_TMP is not set.
tidy_done() {
    local _rc _keep _list _oifs _dir
    _rc="${1:-0}"; _keep=0
    if [ "$_rc" != 0 ] && [ "$_rc" != 77 ]; then _keep=1; fi
    if [ -n "${EMBER_KEEP_TMP:-}" ] && [ "${EMBER_KEEP_TMP}" != 0 ]; then _keep=1; fi
    _list="$TIDY_DIRS"; TIDY_DIRS=""
    _oifs="$IFS"; IFS='
'
    for _dir in $_list; do
        [ -n "$_dir" ] || continue
        if [ "$_keep" = 1 ]; then echo "kept scratch folder: $_dir" >&2
        elif ! tidy_remove "$_dir" && [ -e "$_dir" ]; then echo "kept scratch folder (not fully removed): $_dir" >&2; fi
    done
    IFS="$_oifs"
}

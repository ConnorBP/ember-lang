# Scratch folders for shell tests that take away what they made when they pass. Source it:
#
#   . "$(dirname "$0")/../../tools/test_tmp/tidy.sh"      # path from the script to this file
#   tidy_mk T ember_my_test                               # T is a new folder directly under the temp directory
#
# When the script ends with exit status 0 every folder made here is emptied (files and links
# are unlinked by name, a link is never followed, folders are taken out bottom up) and
# removed. On a failure, or with EMBER_KEEP_TMP=1, the folder is kept and its path printed.
# Only a folder this script made with a unique name, directly under the temp directory,
# is ever touched. A script that needs an EXIT trap of its own (to stop a server, say) writes
# `tidy_trap my_cleanup` instead of `trap my_cleanup EXIT`: my_cleanup runs first, then the folders go.
# A script that leaves with status 77 (skipped) has made nothing worth keeping: that counts as a pass.

TIDY_DIRS=()

_tidy_root() { ( cd -P "${TMPDIR:-/tmp}" 2>/dev/null && pwd -P ); }

# prints the reason a folder must not be removed, nothing when it may be
tidy_refusal() {
    local d="$1" root abs parent
    [ -n "$d" ] || { echo "empty path"; return; }
    case "$d" in *$'\n'*) echo "bad path"; return;; esac
    root="$(_tidy_root)" || { echo "no temp directory"; return; }
    [ "$d" = "/" ] && { echo "the root of the file system"; return; }
    [ -n "${HOME:-}" ] && [ "${d%/}" = "${HOME%/}" ] && { echo "the home folder"; return; }
    [ -L "$d" ] && { echo "a link"; return; }
    [ -d "$d" ] || { echo "not a folder"; return; }
    abs="$(cd -P "$d" 2>/dev/null && pwd -P)" || { echo "not reachable"; return; }
    [ "$abs" = "/" ] && { echo "the root of the file system"; return; }
    [ -n "${HOME:-}" ] && [ "$abs" = "$(cd -P "$HOME" 2>/dev/null && pwd -P)" ] && { echo "the home folder"; return; }
    parent="$(cd -P "$(dirname "$d")" 2>/dev/null && pwd -P)"
    [ "$parent" = "$root" ] || { echo "not directly under the temporary directory ($root)"; return; }
    [ "$abs" != "$root" ] || { echo "the temporary directory itself"; return; }
}

# tidy_remove DIR: empties and removes a folder this script made; refuses anything unsafe (status 1).
tidy_remove() {
    local d="$1" why f
    [ -z "$d" ] || [ -e "$d" ] || [ -L "$d" ] || return 0   # already gone
    why="$(tidy_refusal "$d")"
    if [ -n "$why" ]; then echo "tidy: not removing '$d': $why" >&2; return 1; fi
    # let the script reach everything it wrote (folders a test made read-only), links are not followed
    while IFS= read -r -d '' f; do chmod u+rwx -- "$f" 2>/dev/null; done < <(find -P "$d" -xdev -type d -print0)
    while IFS= read -r -d '' f; do rm -f -- "$f"; done < <(find -P "$d" -xdev -mindepth 1 ! -type d -print0)
    while IFS= read -r -d '' f; do rmdir -- "$f" 2>/dev/null; done < <(find -P "$d" -xdev -depth -mindepth 1 -type d -print0)
    rmdir -- "$d" 2>/dev/null
}

# tidy_mk VAR [PREFIX]: VAR gets the path of a new unique folder directly under the temp directory.
tidy_mk() {
    local __v="$1" __p="${2:-test}" __root __d
    __root="$(_tidy_root)" || return 1
    __d="$(mktemp -d "$__root/${__p}.XXXXXX")" || return 1
    TIDY_DIRS+=("$__d")
    printf -v "$__v" '%s' "$__d"
    if [ -z "$(trap -p EXIT)" ]; then trap 'tidy_done $?' EXIT; fi
}

# tidy_trap [FUNCTION]: the EXIT trap of the script: runs FUNCTION (if given), then tidy_done with the script's status.
tidy_trap() { TIDY_USER_CLEANUP="${1:-}"; trap '_tidy_exit $?' EXIT; }
_tidy_exit() { local rc="$1"; if [ -n "${TIDY_USER_CLEANUP:-}" ]; then "$TIDY_USER_CLEANUP" || true; fi; tidy_done "$rc"; }

# tidy_done [STATUS]: removes the folders when STATUS (default: 0, or 77 = skipped) is 0 and EMBER_KEEP_TMP is not set.
tidy_done() {
    local rc="${1:-0}" d keep=0
    { { [ "$rc" != 0 ] && [ "$rc" != 77 ]; } || { [ -n "${EMBER_KEEP_TMP:-}" ] && [ "${EMBER_KEEP_TMP}" != 0 ]; }; } && keep=1
    for d in ${TIDY_DIRS[@]+"${TIDY_DIRS[@]}"}; do
        if [ "$keep" = 1 ]; then echo "kept scratch folder: $d" >&2
        elif ! tidy_remove "$d" && [ -e "$d" ]; then echo "kept scratch folder (not fully removed): $d" >&2; fi
    done
    TIDY_DIRS=()
}

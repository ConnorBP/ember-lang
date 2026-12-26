#!/usr/bin/env bash
# Proves that tools/ci/check_page_checks_in_ci.py can fail: each case changes a copy of ci.yml or of the exceptions list and the check must
# go red (and say why), after the unchanged tree has passed.   usage: test_check_page_checks_in_ci.sh
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$(cd "$HERE/../.." && pwd)"
CHECK=(python3 -I "$HERE/check_page_checks_in_ci.py")
TMP="$(mktemp -d "${TMPDIR:-/tmp}/page_check_guard.XXXXXX")"
fails=0
expect_red() { # description, grep pattern, extra args...
    local what="$1" pat="$2"; shift 2
    local out; out="$("${CHECK[@]}" "$@" 2>&1)"; local rc=$?
    if [ $rc -ne 0 ] && printf '%s\n' "$out" | grep -q -- "$pat"; then echo "ok   red as it must be: $what"
    else echo "FAIL the check stayed green or said something else: $what (rc $rc)"; printf '%s\n' "$out" | tail -5; fails=$((fails + 1)); fi
}
out="$("${CHECK[@]}" 2>&1)"; rc=$?
if [ $rc -eq 0 ]; then echo "ok   the tree as it is passes"; else echo "FAIL the tree as it is does not pass"; printf '%s\n' "$out" | tail; fails=$((fails + 1)); fi

# a check that no job runs: its line taken out of a copy of ci.yml (and one only mentioned in a comment)
W="$TMP/ci_no_docs.yml"
grep -v 'page_check/docs_check.mjs' "$ROOT/.github/workflows/ci.yml" > "$W"
cmp -s "$W" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: nothing taken out of ci.yml"; fails=$((fails + 1)); }
expect_red "docs_check.mjs run by no job" 'no CI job.*docs_check.mjs' --workflow "$W"
W2="$TMP/ci_comment.yml"
sed 's|^\( *\)\(.*page_check/docs_check.mjs\)|\1# \2|' "$ROOT/.github/workflows/ci.yml" > "$W2"
expect_red "docs_check.mjs only named in a comment" 'no CI job.*docs_check.mjs' --workflow "$W2"
# a new file in the folder
D="$TMP/dir"; mkdir "$D"; cp "$ROOT"/tools/page_check/* "$D"/; : > "$D/zz_new_check.mjs"
expect_red "a new page check that nobody wired" 'no CI job.*zz_new_check.mjs' --dir "$D"
# stale exceptions
E="$TMP/exc.txt"; cp "$ROOT/tools/ci/page_check_exceptions.txt" "$E"; echo 'docs_check.mjs no reason needed' >> "$E"
expect_red "an exception for a check a job runs" 'stale exception.*docs_check.mjs' --exceptions "$E"
cp "$ROOT/tools/ci/page_check_exceptions.txt" "$E"; echo 'zz_gone.mjs it is gone' >> "$E"
expect_red "an exception for a file that is not there" 'stale exception.*zz_gone.mjs' --exceptions "$E"
cp "$ROOT/tools/ci/page_check_exceptions.txt" "$E"; echo 'zz_x.mjs' >> "$E"
expect_red "an exception without a reason" 'without a reason' --exceptions "$E"
[ $fails -eq 0 ] && echo "test_check_page_checks_in_ci: PASS" || { echo "test_check_page_checks_in_ci: $fails FAILED"; exit 1; }

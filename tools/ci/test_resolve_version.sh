#!/usr/bin/env bash
# test_resolve_version.sh - resolve_version.sh: plain labels pass, a label with shell or path characters fails. No build needed.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
fail=0
t() {   # t WANT_RC WANT_OUT REF INPUT DESCRIPTION
  out="$(GITHUB_REF="$3" INPUT_VERSION="$4" bash "$HERE/resolve_version.sh" 2>/dev/null)"; rc=$?
  if [ "$rc" = "$1" ] && [ "$out" = "$2" ]; then echo "ok:   $5"; else echo "FAIL: $5 (rc $rc, out '$out')"; fail=1; fi
}
t 0 'version=v1.2.3' refs/tags/v1.2.3 '' "a tag is the version"
t 0 'version=v1.0.0-rc1' refs/heads/main 'v1.0.0-rc1' "an input is the version"
t 0 'version=dev' refs/heads/main '' "no input is dev"
t 1 '' refs/heads/main '$(id)' "a command substitution is refused"
t 1 '' refs/heads/main 'a"; echo x; "' "a quote and a semicolon are refused"
t 1 '' refs/heads/main '../../x' "a path is refused"
t 1 '' refs/heads/main 'a b' "a space is refused"
t 1 '' refs/tags/'v1`id`' '' "a tag with a backtick is refused"
t 1 '' refs/heads/main "$(printf 'a%.0s' $(seq 1 65))" "65 characters are refused"
exit $fail

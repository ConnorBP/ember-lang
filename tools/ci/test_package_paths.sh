#!/usr/bin/env bash
# test_package_paths.sh - the release packagers refuse a version (or os, arch) that is a path before they make or take away anything. No build needed.
#   tools/ci/test_package_paths.sh [SCRATCH_PARENT]     (the scratch folder is left behind: nothing here deletes)
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$HERE/../.."
T="$(mktemp -d "${1:-${TMPDIR:-/tmp}}/package_paths.XXXXXX")"
fail=0
expect() {   # expect WANT_RC DESCRIPTION COMMAND...
  want="$1"; what="$2"; shift 2
  out="$("$@" 2>&1)"; rc=$?
  if [ "$rc" = "$want" ]; then echo "ok:   $what"; else echo "FAIL: $what (exit $rc, wanted $want)"; echo "$out" | tail -3; fail=1; fi
}
mkdir -p "$T/b" "$T/out"
for v in '../../escape' 'a/b' '.hidden' 'x y' '$(id)' ''; do
  expect 2 "tools/package_release.sh refuses version '$v'" bash "$ROOT/tools/package_release.sh" --build-dir "$T/b" --os linux --arch x86_64 --version "$v" --out-dir "$T/out"
done
expect 2 "tools/package_release.sh refuses os '../x'" bash "$ROOT/tools/package_release.sh" --build-dir "$T/b" --os ../x --arch x86_64 --version v1 --out-dir "$T/out"
expect 2 "tools/package_release.sh refuses arch 'a/b'" bash "$ROOT/tools/package_release.sh" --build-dir "$T/b" --os linux --arch a/b --version v1 --out-dir "$T/out"
# a good label gets past the check (and stops later: the build folder holds no binaries, exit 1)
expect 1 "tools/package_release.sh takes version v1.2.3-rc1" bash "$ROOT/tools/package_release.sh" --build-dir "$T/b" --os linux --arch x86_64 --version v1.2.3-rc1 --out-dir "$T/out"
for v in '../../escape' 'a/b' '.hidden'; do
  expect 2 "scripts/package_release.sh refuses version '$v'" bash "$ROOT/scripts/package_release.sh" "$T/b" "$v"
  expect 2 "scripts/prepare_release.sh refuses version '$v'" bash "$ROOT/scripts/prepare_release.sh" "$v"
done
[ -z "$(ls -A "$T/out")" ] && echo "ok:   nothing was made in the out folder" || { echo "FAIL: the out folder is not empty"; fail=1; }
exit $fail

#!/usr/bin/env bash
# filter_lane_test.sh PRINTER NODE REPO: pocket_filter_ref (native) then filter_lane_test.cjs (web) on its reference, quality 0 and 1.
set -euo pipefail
REF="$1"; NODE="$2"; REPO="$3"
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk D filter_lane_test
for q in 0 1; do
  mkdir -p "$D/q$q"
  "$REF" "$D/q$q" "$q" > /dev/null
  "$NODE" "$REPO/console/tests/filter_lane_test.cjs" "$REPO" "$D/q$q"
done

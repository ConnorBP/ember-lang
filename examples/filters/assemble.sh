#!/bin/sh
# Assemble the filter scripts from parts/: header, shared helpers, the filter's core, the shared glue, the
# plugin attributes, the shared process functions. The VST path has no imports, so each filter is one file;
# this keeps the shared blocks byte-identical. Run from anywhere; `assemble.sh check` fails if a committed script
# differs from its parts.
set -e
cd "$(dirname "$0")"
mode="${1:-write}"
rc=0
for f in howl cascade prism squelch; do
    [ -f parts/$f.core.ember ] || continue
    tmp="$(mktemp)"
    cat parts/$f.head.ember parts/shared_a.ember parts/$f.core.ember parts/shared_b.ember parts/$f.attrs.ember parts/shared_c.ember > "$tmp"
    # the attribute block ends with a lone @realtime that belongs to process_f32: nothing to fix, it is in the parts
    if [ "$mode" = "check" ]; then
        cmp -s "$tmp" ${f}_vst.ember || { echo "assemble: ${f}_vst.ember differs from its parts"; rc=1; }
        rm -f "$tmp"
    else
        mv "$tmp" ${f}_vst.ember
        echo "wrote ${f}_vst.ember"
    fi
done
exit $rc

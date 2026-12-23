#!/usr/bin/env bash
# assemble.sh SYSTEM OUTDIR - lays out the download for one system: both plugins, one README (made from the pieces in
# examples/package, examples/filter_plugin/package and examples/music_plugin/package), the licences. SYSTEM is windows,
# macos or linux. Run from the repository root after a build; the caller zips OUTDIR.
set -euo pipefail
sys="$1"; out="$2"
case "$sys" in windows|macos|linux) ;; *) echo "system?" >&2; exit 2 ;; esac
mkdir -p "$out"
for p in Cinderbox Hearthbox; do
  if [ "$sys" = macos ]; then cp -R "build/VST3/$p.vst3" "$out/"; else cp -r "build/VST3/$p.vst3" "$out/"; fi
done
{
  cat examples/package/README_start.txt
  echo
  cat "examples/package/install_$sys.txt"
  echo
  cat examples/package/hosts.txt
  echo
  echo "=================================================================================================="
  echo "CINDERBOX, THE FILTER"
  echo "=================================================================================================="
  cat examples/filter_plugin/package/README_common.txt
  echo
  echo "=================================================================================================="
  echo "HEARTHBOX, THE MUSIC GENERATOR"
  echo "=================================================================================================="
  cat examples/music_plugin/package/README_hearthbox.txt
} > "$out/README.txt.tmp"
if [ "$sys" = windows ]; then sed 's/$/\r/' "$out/README.txt.tmp" > "$out/README.txt"; else cp "$out/README.txt.tmp" "$out/README.txt"; fi
# (a temporary name is used because cp and sed above read the same file; it is removed with a plain rm of one file)
rm "$out/README.txt.tmp"
{ cat LICENSE; echo; cat THIRD_PARTY_NOTICES.txt; } > "$out/LICENCES.txt"

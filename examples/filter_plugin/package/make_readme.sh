#!/bin/sh
# make_readme.sh windows|macos|linux  -> the README of that package on stdout: the title and what you get, then how to install
# (the part of the system's file before the TAIL line), then how to use it, then the rest of the system's file.
# usage: sh examples/filter_plugin/package/make_readme.sh windows
d=$(dirname "$0")
os="$d/README_$1.txt"
[ -f "$os" ] || { echo "no $os" >&2; exit 2; }
sed -n '1,7p' "$d/README_common.txt"
echo
awk '/^=====TAIL=====$/{exit} {print}' "$os"
sed -n '8,$p' "$d/README_common.txt"
echo
awk 'f{print} /^=====TAIL=====$/{f=1}' "$os"

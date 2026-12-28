#!/usr/bin/env bash
# resolve_version.sh - the version label of a release run: the tag name of a tag push, else the workflow input, else "dev".
# The label ends up in file names and in shell lines of later steps, so only letters, digits, dot, underscore and hyphen are let through (1 to 64 characters).
# The input comes in through the environment (INPUT_VERSION), never through the text of a script.
#   GITHUB_REF=refs/tags/v1.2.3 tools/ci/resolve_version.sh      prints  version=v1.2.3
set -u
v=""
case "${GITHUB_REF:-}" in
  refs/tags/*) v="${GITHUB_REF#refs/tags/}" ;;
  *) v="${INPUT_VERSION:-}"; [ -n "$v" ] || v=dev ;;
esac
if ! [[ "$v" =~ ^[A-Za-z0-9._-]{1,64}$ ]] || [[ "$v" == .* ]]; then
  echo "resolve_version: the version label is not a plain name (letters, digits, . _ -; at most 64; no leading dot)" >&2
  exit 1
fi
echo "version=$v"

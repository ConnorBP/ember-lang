#!/usr/bin/env bash
# prepare_release.sh — prepare a GitHub release for ember.
#
# Usage: scripts/prepare_release.sh <version> [--publish]
#
# Windows (MSYS2/MinGW) only: it packages the buildt/*.exe artifacts.
#
# Without --publish: builds artifacts, generates release notes, creates an
#   annotated git tag AT HEAD, and prints instructions for manual review.
# With --publish: also pushes the tag and creates the GitHub release (requires
#   the gh CLI). Run it from the SAME commit as the review run: the script
#   refuses to (re)use a tag that does not point at HEAD, so binaries are never
#   published under a tag that names different source.
#
# Every step is fatal on failure (set -euo pipefail, no `|| echo WARN`
# fallbacks for required work). Optional artifacts (self-hosted preview, VST3,
# VSIX, zips) are skipped with a WARN when their tool is unavailable, and the
# release notes / upload list / checksums are generated from the files that
# actually exist.
#
# Milestone criteria (checked before proceeding):
#   - Clean git tree (thirdparty/vst3sdk excluded; its state is recorded in the
#     release notes)
#   - ctest passes (same exclusions as CI)
#   - `ember_cli test tests/lang --trust-test-flags` passes (summary line "... passed, 0 failed")
#   - Validation returns 177

set -euo pipefail
shopt -s nullglob

VERSION="${1:-}"
PUBLISH=false
if [[ "${2:-}" == "--publish" ]]; then
    PUBLISH=true
fi

if [[ -z "$VERSION" ]]; then
    echo "Usage: scripts/prepare_release.sh <version> [--publish]"
    echo "  version: e.g., v1.1.0"
    exit 1
fi

# The label ends up in paths that are made and taken away: a plain name only (no slash, no "..", no leading dot).
case "$VERSION" in
    ''|.*|*[!A-Za-z0-9._-]*) echo "error: the version must be a plain name of letters, digits, '.', '_' and '-' (got '$VERSION')" >&2; exit 2 ;;
esac
[ "${#VERSION}" -le 64 ] || { echo "error: the version is longer than 64 characters" >&2; exit 2; }

case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) ;;
    *) echo "FAIL: prepare_release.sh packages Windows binaries (buildt/*.exe); run it from MSYS2/MinGW."; exit 1 ;;
esac

EMBER_DIR="$(cd "$(dirname "$0")/.." && pwd)"
cd "$EMBER_DIR"

echo "=== ember release preparation: $VERSION ==="

# --- Milestone criteria checks ---
echo "[1/5] Checking milestone criteria..."

# Clean tree. The vst3sdk submodule carries a local patch (prior audit F4); it
# is excluded from this gate by an anchored pathspec and recorded in the notes.
if [[ -n "$(git status --porcelain -- . ':(exclude)thirdparty/vst3sdk')" ]]; then
    echo "FAIL: git tree is dirty. Commit or stash changes first."
    git status --short
    exit 1
fi
echo "  OK: clean git tree"

HEAD_SHA="$(git rev-parse HEAD)"

# Tag sanity BEFORE building: an existing tag must point at HEAD, otherwise the
# artifacts built below would be published under a tag naming other source.
TAG_EXISTS=false
if git rev-parse -q --verify "refs/tags/$VERSION" >/dev/null; then
    TAG_SHA="$(git rev-parse "$VERSION^{commit}")"
    if [[ "$TAG_SHA" != "$HEAD_SHA" ]]; then
        echo "FAIL: tag $VERSION already exists at $TAG_SHA, but HEAD is $HEAD_SHA."
        echo "      Refusing to build/publish artifacts from a different commit than the tag."
        exit 1
    fi
    TAG_EXISTS=true
    echo "  OK: tag $VERSION already exists at HEAD"
fi

# Build
echo "  Building..."
if ! cmake --build buildt -j 8 > buildt/release_build.log 2>&1; then
    echo "FAIL: build failed"
    tail -40 buildt/release_build.log
    exit 1
fi

# ctest (same exclusions as CI: the two timing benchmarks + in_context_threads)
echo "  Running ctest..."
# Native MinGW executables write CRLF through a pipe and $(...) keeps the \r,
# so every captured output is normalized to LF before it is matched.
if ! CTEST_OUT=$(cd buildt && ctest -E '^(bench_ember_vs_as|bench_codegen_paths|in_context_threads)$' -LE soak --timeout 60 2>&1 | tr -d '\r'); then
    echo "FAIL: ctest did not pass"
    echo "$CTEST_OUT" | tail -30
    exit 1
fi
CTEST_SUMMARY=$(echo "$CTEST_OUT" | grep -E 'tests passed' | tail -1 || true)
echo "  OK: ctest: $CTEST_SUMMARY"

# Lang tests (ember_cli exits non-zero on any failure; also anchor the summary
# line so "10 failed" can never read as "0 failed")
echo "  Running lang tests..."
if ! LANG_OUT=$(cd buildt && ./ember_cli.exe test ../tests/lang --trust-test-flags 2>&1 | tr -d '\r'); then
    echo "FAIL: lang tests have failures"
    echo "$LANG_OUT" | grep -E '^not ok' | head -40 || true
    echo "$LANG_OUT" | tail -5
    exit 1
fi
LANG_SUMMARY=$(echo "$LANG_OUT" | grep -E '^# [0-9]+/[0-9]+ passed, 0 failed$' | tail -1 || true)
if [[ -z "$LANG_SUMMARY" ]]; then
    echo "FAIL: lang test summary line not found"
    echo "$LANG_OUT" | tail -5
    exit 1
fi
echo "  OK: lang tests: ${LANG_SUMMARY#\# }"

# Validation
echo "  Running validation..."
set +e
(cd buildt && ./ember_cli.exe run ../tests/lang/optimization_validation.ember --fn main \
    --passes constprop,forward,copyprop,instcombine,dce,licm,dse,simplifycfg,bounds-elim,sccp,unroll,spill_elim,peephole,lsr \
    > release_validation.log 2>&1)
VAL=$?
set -e
if [[ "$VAL" != "177" ]]; then
    echo "FAIL: validation returned $VAL (expected 177)"
    tail -20 buildt/release_validation.log
    exit 1
fi
echo "  OK: validation returns 177"

# --- Build artifacts ---
echo "[2/5] Building release artifacts..."

ARTIFACT_DIR="buildt/release-$VERSION"
rm -rf "$ARTIFACT_DIR"          # never ship a stale artifact from an earlier run
mkdir -p "$ARTIFACT_DIR"
echo "$HEAD_SHA" > "$ARTIFACT_DIR/BUILT_FROM_COMMIT"

# Required: native compiler + runner, bundler, runtime stub (fatal if missing)
echo "  Copying ember_cli.exe, ember_bundle.exe, ember_stub_main.exe..."
cp buildt/ember_cli.exe buildt/ember_bundle.exe buildt/ember_stub_main.exe "$ARTIFACT_DIR/"

# Optional: the self-hosted compiler preview. Bundled exactly like the CMake
# ember_selfhost_preview target (it needs PERM_FFI and the runtime stub).
HAVE_SELFHOST=false
echo "  Bundling self-hosted compiler preview (ember_selfhost.exe)..."
if (cd self_hosted && "$EMBER_DIR/buildt/ember_bundle.exe" emberc.ember "$EMBER_DIR/$ARTIFACT_DIR/ember_selfhost.exe" \
        --stub "$EMBER_DIR/buildt/ember_stub_main.exe" --fn main --permissions ffi); then
    HAVE_SELFHOST=true
    echo "  OK: ember_selfhost.exe bundled"
else
    echo "  WARN: could not bundle ember_selfhost.exe (see the bundler error above); it is left out of the release"
    rm -f "$ARTIFACT_DIR/ember_selfhost.exe"
fi
mkdir -p "$ARTIFACT_DIR/self_hosted"
cp self_hosted/*.ember self_hosted/README.md "$ARTIFACT_DIR/self_hosted/"

# Optional: VST3 plugin (if built) — zipped for distribution when `zip` exists
HAVE_VST3=false; HAVE_VST3_ZIP=false
if [ -d "buildt/VST3/Release/ember_gain.vst3" ]; then
    echo "  Packaging VST3 plugin (ember_gain.vst3)..."
    cp -r buildt/VST3/Release/ember_gain.vst3 "$ARTIFACT_DIR/"
    HAVE_VST3=true
    if command -v zip >/dev/null 2>&1; then
        (cd "buildt/VST3/Release" && zip -qr "$EMBER_DIR/$ARTIFACT_DIR/ember_gain.vst3.zip" ember_gain.vst3)
        HAVE_VST3_ZIP=true
    else
        echo "  WARN: zip not found; ember_gain.vst3.zip not created"
    fi
fi
VST3SDK_STATE=""
if [ -e thirdparty/vst3sdk/.git ]; then
    VST3SDK_STATE="$(git -C thirdparty/vst3sdk status --porcelain 2>/dev/null || true)"
fi

# Optional: VSCode extension. Only a real vsce-built .vsix is shipped (a plain
# zip of the directory is not an installable VSIX: no extension.vsixmanifest,
# no [Content_Types].xml, no extension/ prefix).
HAVE_VSIX=false
if [ -d "editors/vscode" ]; then
    echo "  Packaging VSCode extension..."
    # Only a vsce the maintainer installed (and pinned) themselves: the script
    # never fetches packaging tooling from the network on its own.
    if command -v vsce >/dev/null 2>&1 && (cd editors/vscode && vsce package --out "$EMBER_DIR/$ARTIFACT_DIR/ember.vsix" < /dev/null); then
        if unzip -l "$ARTIFACT_DIR/ember.vsix" | grep -q 'extension.vsixmanifest'; then
            HAVE_VSIX=true
            echo "  OK: ember.vsix packaged with vsce"
        else
            echo "  WARN: vsce output has no extension.vsixmanifest; ember.vsix left out"
            rm -f "$ARTIFACT_DIR/ember.vsix"
        fi
    else
        echo "  WARN: vsce not installed or failed (install a pinned @vscode/vsce); ember.vsix is left out of the release"
        rm -f "$ARTIFACT_DIR/ember.vsix"
    fi
    mkdir -p "$ARTIFACT_DIR/vscode_extension"
    cp -r editors/vscode/. "$ARTIFACT_DIR/vscode_extension/"
fi

# AI skill
HAVE_SKILL_ZIP=false
if [ -d "ai-skills" ]; then
    echo "  Packaging AI skill..."
    mkdir -p "$ARTIFACT_DIR/ai-skills"
    cp -r ai-skills/. "$ARTIFACT_DIR/ai-skills/"
    if command -v zip >/dev/null 2>&1; then
        zip -qr "$ARTIFACT_DIR/ember-ai-skill.zip" ai-skills
        HAVE_SKILL_ZIP=true
    else
        echo "  WARN: zip not found; ember-ai-skill.zip not created"
    fi
fi

# Copy docs and examples
cp -r docs examples "$ARTIFACT_DIR/"
cp README.md LICENSE "$ARTIFACT_DIR/"

# The upload list: exactly the files that exist (nullglob: an unmatched pattern
# expands to nothing instead of a literal '*.zip').
UPLOADS=()
for f in "$ARTIFACT_DIR"/*.exe "$ARTIFACT_DIR"/*.zip "$ARTIFACT_DIR"/*.vsix; do UPLOADS+=("$f"); done

# Checksums over EVERY uploaded file; a missing checksum tool is fatal.
if command -v sha256sum >/dev/null 2>&1; then SHA=(sha256sum)
elif command -v shasum >/dev/null 2>&1; then SHA=(shasum -a 256)
else echo "FAIL: neither sha256sum nor shasum found"; exit 1
fi
(cd "$ARTIFACT_DIR" && "${SHA[@]}" "${UPLOADS[@]##*/}" > checksums.sha256)
if [[ ! -s "$ARTIFACT_DIR/checksums.sha256" ]]; then
    echo "FAIL: empty checksums.sha256"; exit 1
fi

echo "  Artifacts in $ARTIFACT_DIR/"

# --- Generate release notes (from the artifacts that actually exist) ---
echo "[3/5] Generating release notes..."

NOTES_FILE="$ARTIFACT_DIR/release_notes.md"
# The PREVIOUS tag (never the one being released: on a --publish re-run HEAD is
# already tagged $VERSION, which would make the change list empty).
LAST_TAG=$(git describe --tags --abbrev=0 --exclude "$VERSION" HEAD 2>/dev/null || true)

{
    echo "# ember $VERSION"
    echo
    echo "Built from commit \`$HEAD_SHA\`. SHA-256 checksums of every uploaded file are in \`checksums.sha256\`"
    echo "(an integrity check only; the release is not signed)."
    echo
    echo "## Release Artifacts"
    echo
    echo "### Compilers"
    echo "- \`ember_cli.exe\` — **native compiler** (C++ JIT, full language support)"
    echo "  Compiles ember scripts to native x86-64 machine code at runtime."
    if $HAVE_SELFHOST; then
        echo "- \`ember_selfhost.exe\` — **self-hosted compiler preview** (ember written in ember, experimental)."
        echo "  Supports a SUBSET of the language. **It compiles its input to native code and runs it with"
        echo "  NO budget, call-depth, stack or division guards and with FFI permission: a looping,"
        echo "  recursing or dividing program can hang or crash the process. Only give it trusted input.**"
    fi
    echo
    echo "### Tools"
    echo "- \`ember_bundle.exe\` — standalone exe bundler (bundle .ember → .exe)"
    echo "- \`ember_stub_main.exe\` — runtime stub for bundled exes"
    if $HAVE_VST3; then
        echo
        echo "### VST3 Plugin"
        echo "- \`ember_gain.vst3/\` — VST3 audio plugin wrapper (ember DSP, hot-reloadable)"
        $HAVE_VST3_ZIP && echo "- \`ember_gain.vst3.zip\` — zipped VST3 plugin"
        if [[ -n "$VST3SDK_STATE" ]]; then
            echo "- Note: built against a locally modified thirdparty/vst3sdk:"
            echo '```'
            echo "$VST3SDK_STATE"
            echo '```'
        fi
    fi
    echo
    echo "### VSCode Extension"
    if $HAVE_VSIX; then
        echo "- \`ember.vsix\` — syntax highlighting, bracket matching, comment toggling. Install with: \`code --install-extension ember.vsix\`"
    fi
    echo "- \`vscode_extension/\` — VSCode extension source directory"
    echo
    echo "### AI Skill"
    $HAVE_SKILL_ZIP && echo "- \`ember-ai-skill.zip\` — AI skill for the ember language"
    echo "- \`ai-skills/\` — AI skill source directory (SKILL.md language reference)"
    echo
    echo "### Other"
    echo "- \`docs/\`, \`examples/\`, \`self_hosted/\` (self-hosted compiler sources)"
    echo "- \`checksums.sha256\` — SHA-256 of every uploaded file"
    echo
    echo "## Changes"
    if [[ -n "$LAST_TAG" ]]; then
        git log "$LAST_TAG"..HEAD --oneline --no-decorate
    else
        git log --oneline -50 --no-decorate
    fi
    echo
    echo "## Test Results"
    echo "- ctest: $CTEST_SUMMARY"
    echo "- lang tests: ${LANG_SUMMARY#\# }"
    echo "- validation: 177 (value-preserving)"
} > "$NOTES_FILE"

echo "  Release notes in $NOTES_FILE"

# --- Create git tag (at HEAD) ---
echo "[4/5] Git tag $VERSION..."
if $TAG_EXISTS; then
    echo "  OK: tag $VERSION already at HEAD"
else
    git tag -a "$VERSION" -m "ember $VERSION release"
    echo "  Created tag $VERSION at $HEAD_SHA"
fi

# --- Publish or print instructions ---
echo "[5/5] Release preparation complete."
echo ""
echo "Artifacts: $ARTIFACT_DIR/"
echo "Notes:     $NOTES_FILE"
echo "Tag:       $VERSION ($HEAD_SHA)"
echo ""

if $PUBLISH; then
    echo "Publishing..."
    git push origin "refs/tags/$VERSION"
    echo "  Pushed tag $VERSION"
    if command -v gh >/dev/null 2>&1; then
        # --verify-tag: never let gh create the tag itself (from the remote
        # default branch, which may not be the commit that was built).
        if gh release create "$VERSION" --verify-tag \
                --title "ember $VERSION" \
                --notes-file "$NOTES_FILE" \
                "${UPLOADS[@]}" "$ARTIFACT_DIR/checksums.sha256"; then
            echo "  GitHub release created (${#UPLOADS[@]} artifacts + checksums.sha256)"
        else
            echo "FAIL: gh release create failed (the tag is pushed; create the release manually)"
            exit 1
        fi
    else
        echo "  gh CLI not found — tag pushed, create the release manually at:"
        echo "  https://github.com/ConnorBP/ember-lang/releases/new?tag=$VERSION"
        echo "  Upload: ${UPLOADS[*]} $ARTIFACT_DIR/checksums.sha256"
    fi
else
    echo "Review the artifacts and notes, then publish (from this same commit) with:"
    echo "  scripts/prepare_release.sh $VERSION --publish"
    echo ""
    echo "Or manually push the tag and create a release at:"
    echo "  https://github.com/ConnorBP/ember-lang/releases/new?tag=$VERSION"
fi

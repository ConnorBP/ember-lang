#!/usr/bin/env bash
# tools/package_release.sh - Package Ember compilers, runtimes, and shipped carts for a target OS/arch.
#
# Usage:
#   bash tools/package_release.sh \
#     --build-dir <cmake-build-dir> \
#     --os <linux|macos|windows> \
#     --arch <x86_64|aarch64|arm64> \
#     --version <vX.Y.Z|dev> \
#     --out-dir <dist-dir>
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BUILD_DIR=""
TARGET_OS=""
TARGET_ARCH=""
VERSION="dev"
OUT_DIR="$REPO_ROOT/dist"

while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) BUILD_DIR="${2:-}"; shift 2 ;;
        --os)        TARGET_OS="${2:-}"; shift 2 ;;
        --arch)      TARGET_ARCH="${2:-}"; shift 2 ;;
        --version)   VERSION="${2:-}"; shift 2 ;;
        --out-dir)   OUT_DIR="${2:-}"; shift 2 ;;
        *)
            echo "usage: $0 --build-dir DIR --os linux|macos|windows --arch x86_64|aarch64|arm64 --version VER --out-dir DIR" >&2
            exit 2
            ;;
    esac
done

if [ -z "$BUILD_DIR" ] || [ ! -d "$BUILD_DIR" ] || [ -z "$TARGET_OS" ] || [ -z "$TARGET_ARCH" ]; then
    echo "error: --build-dir, --os, and --arch are required" >&2
    exit 2
fi

# The label ends up in paths that are made and taken away: a plain name only (no slash, no "..", no leading dot).
case "$VERSION" in
    ''|.*|*[!A-Za-z0-9._-]*) echo "error: the version must be a plain name of letters, digits, '.', '_' and '-' (got '$VERSION')" >&2; exit 2 ;;
esac
[ "${#VERSION}" -le 64 ] || { echo "error: the version is longer than 64 characters" >&2; exit 2; }
case "$TARGET_OS" in linux|macos|windows) ;; *) echo "error: --os must be linux, macos or windows" >&2; exit 2 ;; esac
case "$TARGET_ARCH" in x86_64|aarch64|arm64) ;; *) echo "error: --arch must be x86_64, aarch64 or arm64" >&2; exit 2 ;; esac

EXE=""
if [ "$TARGET_OS" = "windows" ]; then
    EXE=".exe"
fi

PKG_NAME="ember-${VERSION}-${TARGET_OS}-${TARGET_ARCH}"
STAGE_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/ember_rel.XXXXXX")"
trap 'rm -rf "$STAGE_ROOT"' EXIT
PKG_DIR="$STAGE_ROOT/$PKG_NAME"
mkdir -p "$PKG_DIR/bin" "$PKG_DIR/carts" "$PKG_DIR/self_hosted" "$OUT_DIR"
OUT_DIR="$(cd "$OUT_DIR" && pwd)"   # zip runs in another folder below: a relative --out-dir must still be the same place

copied_bins=0
copy_bin() {
    local base="$1"
    local src=""
    for cand in "$BUILD_DIR/${base}${EXE}" "$BUILD_DIR/Release/${base}${EXE}" "$BUILD_DIR/bin/${base}${EXE}"; do
        if [ -f "$cand" ]; then
            src="$cand"
            break
        fi
    done
    if [ -n "$src" ]; then
        cp "$src" "$PKG_DIR/bin/${base}${EXE}"
        chmod 755 "$PKG_DIR/bin/${base}${EXE}" 2>/dev/null || true
        echo "  + bin/${base}${EXE}"
        copied_bins=$((copied_bins + 1))
    fi
}

echo "== Packaging $PKG_NAME from $BUILD_DIR"
copy_bin "ember_cli"
copy_bin "ember_bundle"
copy_bin "ember_stub_main"
copy_bin "console_run"
copy_bin "ember_pocket_native"

if [ "$copied_bins" -eq 0 ]; then
    echo "error: no Ember binaries found in $BUILD_DIR" >&2
    exit 1
fi

# Bundle Linux x86_64 desktop entry and hicolor icons when ember_pocket_native is present.
if [ "$TARGET_OS" = "linux" ] && [ "$TARGET_ARCH" = "x86_64" ] && [ -f "$PKG_DIR/bin/ember_pocket_native" ]; then
    desktop_src="$REPO_ROOT/console/linux/ember-pocket.desktop"
    if [ -f "$desktop_src" ]; then
        mkdir -p "$PKG_DIR/share/applications"
        cp "$desktop_src" "$PKG_DIR/share/applications/ember-pocket.desktop"
        chmod 644 "$PKG_DIR/share/applications/ember-pocket.desktop"
        echo "  + share/applications/ember-pocket.desktop"
    fi
    for sz in 192 512; do
        icon_src="$REPO_ROOT/tools/pwa/icons/icon-${sz}.png"
        if [ -f "$icon_src" ]; then
            mkdir -p "$PKG_DIR/share/icons/hicolor/${sz}x${sz}/apps"
            cp "$icon_src" "$PKG_DIR/share/icons/hicolor/${sz}x${sz}/apps/ember-pocket.png"
            chmod 644 "$PKG_DIR/share/icons/hicolor/${sz}x${sz}/apps/ember-pocket.png"
            echo "  + share/icons/hicolor/${sz}x${sz}/apps/ember-pocket.png"
        fi
    done
fi

# Bundle built VST3 plug-in directories (e.g. ember_gain.vst3) when present.
if [ -d "$BUILD_DIR/VST3" ]; then
    for bundle in "$BUILD_DIR/VST3"/*.vst3; do
        [ -d "$bundle" ] || continue
        bname="$(basename "$bundle")"
        mkdir -p "$PKG_DIR/VST3"
        cp -R "$bundle" "$PKG_DIR/VST3/$bname"
        echo "  + VST3/$bname"
    done
fi

# On Windows/MinGW, bundle required MinGW runtime DLLs next to the .exe binaries so archives are self-contained.
if [ "$TARGET_OS" = "windows" ]; then
    for dll in libgcc_s_seh-1.dll libstdc++-6.dll libwinpthread-1.dll; do
        for d in /mingw64/bin /ucrt64/bin "$(dirname "$(command -v g++ 2>/dev/null || echo /bin/true)")"; do
            if [ -f "$d/$dll" ]; then
                cp "$d/$dll" "$PKG_DIR/bin/$dll"
                echo "  + bin/$dll"
                break
            fi
        done
    done
fi

# Copy shipped bundled Ember Pocket carts and 24x24 BMP icons.
if [ -d "$REPO_ROOT/console/carts" ]; then
    for f in "$REPO_ROOT/console/carts"/*.ember; do
        [ -f "$f" ] || continue
        cp "$f" "$PKG_DIR/carts/"
    done
    for d in "$REPO_ROOT/console/carts"/*/; do
        [ -d "$d" ] || continue
        name="$(basename "$d")"
        [ -f "$d/icon.bmp" ] && cp "$d/icon.bmp" "$PKG_DIR/carts/${name}.bmp"
    done
fi

# Copy self-hosted Ember compiler sources.
if [ -d "$REPO_ROOT/self_hosted" ]; then
    for f in "$REPO_ROOT/self_hosted"/*.ember; do
        [ -f "$f" ] || continue
        cp "$f" "$PKG_DIR/self_hosted/"
    done
fi

# Copy top-level documentation & license.
for doc in LICENSE README.md THIRD_PARTY_NOTICES.txt; do
    [ -f "$REPO_ROOT/$doc" ] && cp "$REPO_ROOT/$doc" "$PKG_DIR/"
done

GIT_SHA="$(git -C "$REPO_ROOT" rev-parse --short HEAD 2>/dev/null || echo unknown)"
cat > "$PKG_DIR/RELEASE_INFO.txt" << EOF
Ember Language & Ember Pocket Release
Version:  $VERSION
Platform: $TARGET_OS-$TARGET_ARCH
Commit:   $GIT_SHA
BuiltUTC: $(date -u +%Y-%m-%dT%H:%M:%SZ)
EOF

if [ "$TARGET_OS" = "windows" ]; then
    ARCHIVE="$OUT_DIR/${PKG_NAME}.zip"
    rm -f "$ARCHIVE"
    if command -v zip >/dev/null 2>&1; then
        (cd "$STAGE_ROOT" && zip -q -r "$ARCHIVE" "$PKG_NAME")
    else
        python3 -c '
import os, sys, zipfile
root, name, out = sys.argv[1], sys.argv[2], sys.argv[3]
with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED) as zf:
    base = os.path.join(root, name)
    for dp, _, fns in os.walk(base):
        for fn in sorted(fns):
            fp = os.path.join(dp, fn)
            zf.write(fp, os.path.relpath(fp, root))
' "$STAGE_ROOT" "$PKG_NAME" "$ARCHIVE"
    fi
else
    ARCHIVE="$OUT_DIR/${PKG_NAME}.tar.gz"
    rm -f "$ARCHIVE"
    tar -C "$STAGE_ROOT" -czf "$ARCHIVE" "$PKG_NAME"
fi

echo "== Wrote $ARCHIVE ($(wc -c < "$ARCHIVE" | tr -d ' ') bytes)"

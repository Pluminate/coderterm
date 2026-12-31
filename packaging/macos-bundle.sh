#!/bin/bash
# Assemble a self-contained, ad-hoc-signed CoderTerm.app from an existing build.
# Usage: packaging/macos-bundle.sh <build-dir> <out-dir> [version]
# Prints nothing on success except progress; the app lands at <out-dir>/CoderTerm.app.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$1"
OUT_DIR="$2"
VERSION="${3:-1.1.0}"
APP="$OUT_DIR/CoderTerm.app"

BIN="$BUILD_DIR/coderterm"
[ -x "$BIN" ] || { echo "error: $BIN not found." >&2; exit 1; }

QT_DIR="${QT_DIR:-$(brew --prefix qt 2>/dev/null || true)}"
MACDEPLOYQT="$QT_DIR/bin/macdeployqt"
[ -x "$MACDEPLOYQT" ] || MACDEPLOYQT="$(command -v macdeployqt || true)"
[ -n "$MACDEPLOYQT" ] || { echo "error: macdeployqt not found (set QT_DIR)." >&2; exit 1; }

echo "==> Assembling CoderTerm.app ($VERSION)..."
rm -rf "$APP"
mkdir -p "$APP/Contents/MacOS" "$APP/Contents/Resources"
cp "$BIN" "$APP/Contents/MacOS/coderterm"
cp "$ROOT/packaging/icon.icns" "$APP/Contents/Resources/icon.icns"

cat > "$APP/Contents/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
  <key>CFBundleName</key><string>CoderTerm</string>
  <key>CFBundleDisplayName</key><string>CoderTerm</string>
  <key>CFBundleIdentifier</key><string>com.pluminate.coderterm</string>
  <key>CFBundleExecutable</key><string>coderterm</string>
  <key>CFBundleIconFile</key><string>icon</string>
  <key>CFBundlePackageType</key><string>APPL</string>
  <key>CFBundleShortVersionString</key><string>$VERSION</string>
  <key>CFBundleVersion</key><string>$VERSION</string>
  <key>LSMinimumSystemVersion</key><string>12.0</string>
  <key>NSHighResolutionCapable</key><true/>
  <key>NSMicrophoneUsageDescription</key><string>A program running in CoderTerm records your voice, when you ask it to.</string>
  <key>NSSpeechRecognitionUsageDescription</key><string>A program running in CoderTerm writes down what you said, on this Mac.</string>
  <key>NSSupportsAutomaticGraphicsSwitching</key><true/>
  <key>NSServices</key><array>
    <dict>
      <key>NSMenuItem</key><dict><key>default</key><string>Open in CoderTerm</string></dict>
      <key>NSMessage</key><string>openFile</string>
      <key>NSSendFileTypes</key><array><string>public.folder</string></array>
    </dict>
  </array>
</dict></plist>
PLIST

echo "==> Bundling Qt libraries with macdeployqt..."
"$MACDEPLOYQT" "$APP" -always-overwrite >/dev/null 2>&1 || echo "warning: macdeployqt reported errors." >&2

for rp in $(otool -l "$APP/Contents/MacOS/coderterm" | awk '/LC_RPATH/{f=1} f&&/path /{print $2; f=0}' | grep -v '^@'); do
  install_name_tool -delete_rpath "$rp" "$APP/Contents/MacOS/coderterm" 2>/dev/null || true
done

# SIGN_IDENTITY="Developer ID Application: ..." -> hardened runtime + timestamp (notarizable).
# Unset -> ad-hoc signature (local use only).
if [ -n "${SIGN_IDENTITY:-}" ]; then
  echo "==> Signing with: $SIGN_IDENTITY"
  FLAGS=(--force --options runtime --timestamp --sign "$SIGN_IDENTITY")
  [ -n "${SIGN_KEYCHAIN:-}" ] && FLAGS+=(--keychain "$SIGN_KEYCHAIN")
  # Sign nested code first (inside-out); --deep is not reliable for notarization.
  while IFS= read -r f; do
    codesign "${FLAGS[@]}" "$f"
  done < <(find "$APP/Contents" \( -name '*.dylib' -o -name '*.so' \) -type f)
  while IFS= read -r f; do
    codesign "${FLAGS[@]}" "$f"
  done < <(find "$APP/Contents/Frameworks" -name '*.framework' -maxdepth 1 2>/dev/null)
  ENTITLEMENTS="$ROOT/packaging/macos-entitlements.plist" # the hardened runtime needs it for the microphone
  codesign "${FLAGS[@]}" --entitlements "$ENTITLEMENTS" "$APP/Contents/MacOS/coderterm"
  codesign "${FLAGS[@]}" --entitlements "$ENTITLEMENTS" "$APP"
  codesign --verify --deep --strict --verbose=2 "$APP"
else
  echo "==> Signing ad-hoc..."
  codesign --force --deep --sign - "$APP"
fi

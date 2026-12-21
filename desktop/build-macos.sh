#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
app="${1:-$PWD/target/Mimo Pocket.app}"
cargo build --locked --release
bin="$app/Contents/MacOS"
resources="$app/Contents/Resources"
mkdir -p "$bin" "$resources/companion" "$resources/web/fonts"
cp target/release/mimo-pocket "$bin/MimoPocket"
cp ../companion/*.py ../companion/dashboard.html "$resources/companion/"
cp ../web/fonts/*.woff2 "$resources/web/fonts/"
cp ../firmware/*OFL.txt "$resources/"
cp Info.plist "$app/Contents/"
cp PocketWhite.icns "$resources/"
if [[ -n "${MIMO_LIBRARY:-}" ]]; then printf "%s\n" "$MIMO_LIBRARY" > "$resources/library.path"; fi
codesign --force --sign - "$app"
codesign --verify --strict "$app"

#!/bin/zsh
set -eu
cd "${0:A:h}"
app="$PWD/build/DimLid.app"
if [[ "$(uname -m)" != arm64 ]]; then
    print -u2 "息幕当前仅支持 Apple 芯片，请在原生终端中构建。"
    exit 1
fi
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources"
cp Info.plist "$app/Contents/Info.plist"
plutil -lint "$app/Contents/Info.plist"
xcrun swiftc -O -target arm64-apple-macosx13.0 Sources/*.swift -o "$app/Contents/MacOS/DimLid"
xcrun swift Icon.swift build/AppIcon.iconset
iconutil -c icns build/AppIcon.iconset -o "$app/Contents/Resources/AppIcon.icns"
codesign --force --sign - --timestamp=none "$app"
codesign --verify --strict --verbose=2 "$app"

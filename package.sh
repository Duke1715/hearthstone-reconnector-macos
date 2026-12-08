#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
app='build/Hearthstone Reconnect.app'
codesign --verify --deep --strict "$app"
version=$(/usr/libexec/PlistBuddy -c 'Print CFBundleShortVersionString' "$app/Contents/Info.plist")
name="Hearthstone-Reconnect-${version}-macOS-$(uname -m)"
mkdir -p "dist/$name"
ditto "$app" "dist/$name/Hearthstone Reconnect.app"
cp README.txt START-HERE.txt LICENSE NOTICE "dist/$name/"
ditto -c -k --sequesterRsrc --keepParent "dist/$name" "dist/$name.zip"
unzip -t "dist/$name.zip"

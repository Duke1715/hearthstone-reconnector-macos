#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"
mkdir -p build
sdk="$(xcrun --show-sdk-path)"
if [[ -f "$sdk/usr/include/c++/v1/array" ]]; then
    export CPLUS_INCLUDE_PATH="$sdk/usr/include/c++/v1${CPLUS_INCLUDE_PATH:+:$CPLUS_INCLUDE_PATH}"
fi
xcrun clang++ -std=c++17 -mmacosx-version-min=12.0 -Wall -Wextra -Werror -O2 src/main.cpp -lpcap -o build/hsreconnect
xcrun clang++ -std=c++17 -Wall -Wextra -Werror -O2 tests/packet_test.cpp -o build/packet_test
./build/packet_test
xcrun clang++ -std=c++17 -Wall -Wextra -Werror -O2 tests/game_log_test.cpp -o build/game_log_test
./build/game_log_test
xcrun clang++ -std=c++17 -Wall -Wextra -Werror -O2 tests/session_test.cpp -lpcap -o build/session_test
app="build/Hearthstone Reconnect.app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Resources" build/module-cache
cp build/hsreconnect "$app/Contents/Resources/hsreconnect"
xcrun swiftc -swift-version 5 -target "$(uname -m)-apple-macos12.0" -O -module-cache-path build/module-cache src/App.swift src/SessionClient.swift -framework AppKit -o "$app/Contents/MacOS/HearthstoneReconnect"
cat > "$app/Contents/Info.plist" <<'PLIST'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict>
<key>CFBundleExecutable</key><string>HearthstoneReconnect</string>
<key>CFBundleIdentifier</key><string>local.hearthstone.reconnect.prototype</string>
<key>CFBundleName</key><string>Hearthstone Reconnect</string>
<key>CFBundlePackageType</key><string>APPL</string>
<key>CFBundleShortVersionString</key><string>0.3.3</string>
<key>CFBundleVersion</key><string>6</string>
<key>LSMinimumSystemVersion</key><string>12.0</string>
<key>NSHighResolutionCapable</key><true/>
</dict></plist>
PLIST
codesign --force --sign - "$app/Contents/Resources/hsreconnect"
codesign --force --sign - "$app"
codesign --verify --deep --strict "$app"
printf 'Built: %s\n' "$PWD/$app"

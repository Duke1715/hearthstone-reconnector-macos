# Hearthstone Reconnect for macOS

A native macOS utility with a floating **Reconnect** button that lets Hearthstone re-establish its current match connection. The app can identify the game server from Hearthstone's log and reset the matching local IPv4 TCP connection.

![Compact English settings window and floating Reconnect overlay](docs/compact-ui.png)

The settings screenshot shows example connection data.

## Quick start

1. Build the app or open the Apple Silicon release. Quit any older copy first.
2. Open **Hearthstone Reconnect.app** and approve the macOS administrator prompt. Authorization lasts until you quit the app.
3. Click **Local Test**. The output should show `PASS` and exit code `0`.
4. Choose your installed **Hearthstone.app**, start a practice match, and click **Diagnose**. Leave **Local Port** blank for automatic selection. Look for **Server from log** and **Auto-selected**.
5. Click **Overlay Only**, return to Hearthstone, and click **Reconnect**. Check that the game returns to the same match.

Drag the overlay by the **Hearthstone** label. Use **⋯** for settings or **Quit** to stop the app and its helper. The **HS ↻** menu can show the overlay again.

If diagnostics show multiple candidates, capture the output and the current `Hearthstone.log`. Use a manual local port only when you have identified the correct connection.

## Build and test

Requires macOS 12 or later and Xcode Command Line Tools. The build targets the Mac's architecture and applies an ad-hoc signature.

```sh
bash build.sh
open 'build/Hearthstone Reconnect.app'
```

`build.sh` runs the packet and log parser tests. Run `./build/session_test` to test the local helper protocol without administrator access. Use `bash package.sh` to create a ZIP in `dist/`.

## Current version

**0.3.2** adds a narrower 448 × 334 pt settings window, a 186 × 88 pt floating overlay, and English UI and diagnostics. The connection reset mechanism is the same as in **0.3.1**, which the developer confirmed working on their laptop.

Only IPv4 TCP connections are supported. VPNs and fullscreen modes can affect behavior. The distribution is ad-hoc signed. If macOS blocks launch after extraction, see [START-HERE.txt](START-HERE.txt).

See [README.txt](README.txt) for how the helper works, CLI usage, and diagnostic details. This is an independent utility and is unaffiliated with Blizzard Entertainment.

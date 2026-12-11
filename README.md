# Hearthstone Reconnect for macOS

**English** · [Русский](README.ru.md)

[Project website](https://duke1715.github.io/hearthstone-reconnector-macos/)

Hearthstone Reconnect puts a small **Reconnect** button over the game. If you need to reconnect during a match, click it to drop the current connection and let Hearthstone reconnect on its own. You can leave the game open the whole time.

![Hearthstone Reconnect settings and floating button, with example diagnostics](docs/compact-ui.png)

## Install on your Mac

Download the ZIP for your Mac. Choose **arm64** for Apple Silicon or **x86_64** for Intel. [Releases](https://github.com/Duke1715/hearthstone-reconnector-macos/releases/latest)

Unzip it and open **Hearthstone Reconnect.app**. On launch, macOS asks for an administrator password so the helper can reset the connection later. That approval lasts until you quit the app.

If macOS blocks the downloaded app, see the [first-launch instructions](START-HERE.txt).

## Try it in a practice match

1. Click **Local Test**. If you see `PASS` and exit code `0`, the helper is ready.
2. Use **Choose Game…** to select your `Hearthstone.app`. Start a practice match, leave **Local Port** blank, and click **Diagnose**. Look for **Server from log** and **Auto-selected** to see which connection the app picked.
3. Click **Overlay Only**, go back to the game, and click **Reconnect**. Check that you land back in the same match.

Drag the overlay by the **Hearthstone** label. Click **⋯** to reopen settings or use the **HS ↻** menu if you hid the overlay.

If **Diagnose** finds several connections and can't pick one, save the output and the current `Hearthstone.log`. Fill in **Local Port** only if you know which connection belongs to the match. The app supports IPv4 TCP. VPNs and fullscreen mode can affect how it behaves.

## Build from source

On a Mac running macOS 12 or later with Xcode Command Line Tools installed, run this from the repository folder.

```sh
bash build.sh
open 'build/Hearthstone Reconnect.app'
```

The build runs the packet and log parser tests. Run `./build/session_test` to test the connection between the app and its helper. To make your own ZIP, run `bash package.sh` after building.

[How the helper works and how to use the command line](README.txt)

## License and credit

[Duke1715](https://github.com/Duke1715) developed the original macOS project. It is licensed under the [Apache License 2.0](LICENSE). If you share a fork or a modified build, preserve the original credit from [NOTICE](NOTICE) as described in section 4 of the license.

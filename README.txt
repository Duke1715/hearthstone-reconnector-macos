Hearthstone Reconnect 0.3.3 for macOS

Requirements
-------------
The native app targets macOS 12.0 and builds for the Mac's architecture.
Release packages are ad-hoc signed. See START-HERE.txt for first launch.
Choose arm64 for Apple Silicon or x86_64 for Intel.
Hearthstone's IPv4 TCP match connection is supported. IPv6 and UDP are
outside the scope of this build.

Settings and overlay
--------------------
Choose the installed Hearthstone.app. The game path and overlay position
are saved across launches. A local port is specific to the current
connection and is not saved. Leave the field blank for automatic selection.

Diagnose lists connections and shows the game log and automatic selection.
Reconnect asks the authorized helper to reset the chosen connection.
Local Test uses two loopback connections to check that the reset affects
one socket while the other can still transfer data.

Overlay Only hides Settings. The floating panel accepts clicks without
activating the app. Drag it by the Hearthstone label; the app brings it
back inside a visible screen when displays change. The overlay supports
Spaces and includes the fullscreen auxiliary window behavior. Use the
HS ↻ menu to show or hide it, reopen Settings, or quit.

Session and connection selection
--------------------------------
A macOS administrator prompt starts the session helper from the app
bundle. The app and helper verify their peers over a temporary local Unix
socket. The only commands are PING, SELFTEST, RESET, and QUIT. The session
ends when the app exits. To recover a disconnected session, click
Authorize Session in Settings. There is no installed background service
and the password is handled by the system dialog.

The helper uses the exact Hearthstone executable path and checks that the
game belongs to the app's user. It looks for the server in a recent
Hearthstone.log or GameNetLogger.log under the game installation's Logs
directory, inside the app's Resources/Logs directory, or under the user's
Library/Logs/Blizzard/Hearthstone. It reads up to the last 8 MiB of each
candidate and skips symbolic links and logs from before the game started.

A server address from the log must match one established socket exactly.
Without a log endpoint, automatic selection requires a single candidate
on remote port 1119. Conflicting logs or ambiguous sockets stop the
automatic selection. You can specify a local port for a known connection.

The helper waits for a fresh ACK on the selected connection and rechecks
the process and socket before sending a single local IPv4 TCP reset via
lo0. The socket status check tells you whether the original connection
left ESTABLISHED. Verify return to the match in Hearthstone. VPNs and
network filters can affect results. No packet capture files are written.

Build and CLI
-------------
From the repository root on a Mac with Xcode Command Line Tools:

  bash build.sh
  ./build/session_test
  ./build/hsreconnect --help
  ./build/hsreconnect --inspect-test
  sudo ./build/hsreconnect --self-test
  ./build/hsreconnect --app '/Applications/Hearthstone/Hearthstone.app' --list
  bash package.sh

--inspect-test checks local socket identification and shutdown.
--self-test runs the privileged local reset test. It does not require the game.
--list diagnoses game connections. Manual selection accepts --local-port
and --remote IPv4:port. With --reset, exit 0 means the original socket left
ESTABLISHED, exit 2 means the reset was unconfirmed, and exit 1 is an error.

GitHub builds and releases
--------------------------
Pull requests to main and pushes to main build on both Apple Silicon
(arm64) and Intel (x86_64). Download a build from its Actions run.

To publish a release, update CFBundleShortVersionString and CFBundleVersion
in build.sh and push the change to main. Once the builds pass, a repository
admin can push a matching tag such as v0.3.3. GitHub publishes both ZIPs
and SHA256SUMS.txt after the builds and checks pass. The tag must point to a
commit on main. Release tags are protected against updates and deletion.

Verification and diagnostics
----------------------------
The developer confirmed that 0.3.1 worked on their laptop. Version 0.3.2
changes the layout, English strings, and build packaging. See the GitHub
README for the build instructions.

When sharing diagnostics, review the output and game log first. They can
include your username, local paths, IP addresses, and process IDs.

Uninstall
---------
Quit the app and remove the app bundle. The game path and overlay
coordinates remain in the user preferences for
local.hearthstone.reconnect.prototype.

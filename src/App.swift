import AppKit
import UniformTypeIdentifiers

// Non-key panel controls must accept the first click without activating the app.
final class OverlayButton: NSButton {
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    override var needsPanelToBecomeKey: Bool { false }
}
final class OverlayPanel: NSPanel {
    override var canBecomeKey: Bool { false }
    override var canBecomeMain: Bool { false }
}
final class DragHeader: NSView {
    override func hitTest(_ point: NSPoint) -> NSView? {
        super.hitTest(point) == nil ? nil : self
    }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }
    override func mouseDown(with event: NSEvent) { window?.performDrag(with: event) }
}

final class AppDelegate: NSObject, NSApplicationDelegate, NSWindowDelegate {
    private var window: NSWindow!
    private let path = NSTextField(string: "/Applications/Hearthstone/Hearthstone.app")
    private let port = NSTextField(string: "")
    private let output = NSTextView()
    private var buttons: [NSButton] = []
    private var overlay: OverlayPanel!
    private var overlayButton: OverlayButton!
    private let overlayStatus = NSTextField(labelWithString: "Ready")
    private var statusItem: NSStatusItem!
    private var busy = false
    private var session: SessionClient?
    private var sessionReady = false
    private var authorizeButton: NSButton!
    private let worker = DispatchQueue(label: "local.hearthstone.reconnect.requests", qos: .userInitiated)

    func applicationDidFinishLaunching(_ notification: Notification) {
        let menu = NSMenu()
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "Quit Hearthstone Reconnect", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appMenu.insertItem(withTitle: "Settings…", action: #selector(showSettings), keyEquivalent: ",", at: 0)
        appMenu.insertItem(withTitle: "Toggle Overlay", action: #selector(toggleOverlay), keyEquivalent: "", at: 1)
        appMenu.insertItem(withTitle: "Overlay Only", action: #selector(overlayOnly), keyEquivalent: "w", at: 2)
        let item = NSMenuItem(); item.submenu = appMenu; menu.addItem(item)
        let edit = NSMenu()
        edit.addItem(withTitle: "Copy", action: #selector(NSText.copy(_:)), keyEquivalent: "c")
        edit.addItem(withTitle: "Paste", action: #selector(NSText.paste(_:)), keyEquivalent: "v")
        edit.addItem(withTitle: "Select All", action: #selector(NSText.selectAll(_:)), keyEquivalent: "a")
        let editItem = NSMenuItem(title: "Edit", action: nil, keyEquivalent: ""); editItem.submenu = edit; menu.addItem(editItem)
        NSApp.mainMenu = menu
        window = NSWindow(contentRect: NSRect(x: 0, y: 0, width: 448, height: 334),
            styleMask: [.titled, .closable, .miniaturizable, .resizable], backing: .buffered, defer: false)
        window.title = "Hearthstone Reconnect"
        window.isReleasedWhenClosed = false
        window.contentMinSize = NSSize(width: 414, height: 300)
        path.stringValue = UserDefaults.standard.string(forKey: "gamePath") ?? path.stringValue
        path.lineBreakMode = .byTruncatingMiddle
        path.setAccessibilityLabel("Hearthstone application path")
        path.setContentCompressionResistancePriority(.defaultLow, for: .horizontal)
        path.toolTip = "Path to Hearthstone.app"

        let stack = NSStackView()
        stack.orientation = .vertical
        stack.alignment = .leading
        stack.spacing = 9
        stack.translatesAutoresizingMaskIntoConstraints = false
        let content = window.contentView!
        content.addSubview(stack)
        NSLayoutConstraint.activate([
            stack.leadingAnchor.constraint(equalTo: content.leadingAnchor, constant: 16),
            stack.trailingAnchor.constraint(equalTo: content.trailingAnchor, constant: -16),
            stack.topAnchor.constraint(equalTo: content.topAnchor, constant: 16),
            stack.bottomAnchor.constraint(equalTo: content.bottomAnchor, constant: -16)
        ])

        let chooseGame = button("Choose Game…", #selector(choose))
        chooseGame.setContentHuggingPriority(.required, for: .horizontal)
        addRow(NSStackView(views: [path, chooseGame]), to: stack)
        port.placeholderString = "Auto (from game log)"
        port.setAccessibilityLabel("Local port")
        let portLabel = NSTextField(labelWithString: "Local Port")
        portLabel.setContentHuggingPriority(.required, for: .horizontal)
        addRow(NSStackView(views: [portLabel, port]), to: stack)

        let diagnoseButton = button("Diagnose", #selector(diagnose))
        window.initialFirstResponder = diagnoseButton
        let actions = NSStackView(views: [diagnoseButton,
            button("Reconnect", #selector(reset)), button("Local Test", #selector(test)),
            button("Overlay Only", #selector(overlayOnly))])
        actions.spacing = 6
        stack.addArrangedSubview(actions)

        let scroll = NSScrollView()
        scroll.hasVerticalScroller = true
        scroll.autohidesScrollers = true
        scroll.borderType = .bezelBorder
        output.isEditable = false
        output.isSelectable = true
        output.setAccessibilityLabel("Diagnostic output")
        output.font = .monospacedSystemFont(ofSize: 11, weight: .regular)
        output.textContainerInset = NSSize(width: 7, height: 8)
        output.autoresizingMask = [.width]
        output.isHorizontallyResizable = false
        output.isVerticallyResizable = true
        output.minSize = .zero
        output.maxSize = NSSize(width: CGFloat.greatestFiniteMagnitude, height: CGFloat.greatestFiniteMagnitude)
        output.frame.size = NSSize(width: 414, height: 120)
        output.textContainer?.widthTracksTextView = true
        scroll.documentView = output
        stack.addArrangedSubview(scroll)
        scroll.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
        scroll.heightAnchor.constraint(greaterThanOrEqualToConstant: 100).isActive = true
        output.string = "Start a match, then click Diagnose to check which connection will be used."

        authorizeButton = button("Authorize Session…", #selector(authorizeSession))
        let quit = NSButton(title: "Quit", target: self, action: #selector(quitApp))
        let footer = NSStackView(views: [authorizeButton, NSView(), quit])
        addRow(footer, to: stack)
        window.center(); window.makeKeyAndOrderFront(nil); NSApp.activate(ignoringOtherApps: true)
        createOverlay()
        statusItem = NSStatusBar.system.statusItem(withLength: NSStatusItem.variableLength)
        statusItem.button?.title = "HS ↻"
        let statusMenu = NSMenu()
        statusMenu.addItem(withTitle: "Settings…", action: #selector(showSettings), keyEquivalent: "")
        statusMenu.addItem(withTitle: "Toggle Overlay", action: #selector(toggleOverlay), keyEquivalent: "")
        statusMenu.addItem(NSMenuItem.separator())
        statusMenu.addItem(withTitle: "Quit Hearthstone Reconnect", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        statusItem.menu = statusMenu
        authorizeSession()
    }
    private func createOverlay() {
        let bounds = NSRect(x: 0, y: 0, width: 186, height: 88)
        overlay = OverlayPanel(contentRect: bounds,
            styleMask: [.borderless, .nonactivatingPanel], backing: .buffered, defer: false)
        overlay.level = .floating
        overlay.title = "Hearthstone Reconnect Overlay"
        overlay.hidesOnDeactivate = false
        overlay.becomesKeyOnlyIfNeeded = true
        overlay.collectionBehavior = [.canJoinAllSpaces, .fullScreenAuxiliary, .ignoresCycle]
        overlay.isReleasedWhenClosed = false
        overlay.isOpaque = false; overlay.backgroundColor = .clear; overlay.hasShadow = true
        let content = NSVisualEffectView(frame: bounds)
        content.material = .hudWindow; content.state = .active; content.blendingMode = .behindWindow
        content.wantsLayer = true; content.layer?.cornerRadius = 12; content.layer?.masksToBounds = true
        overlay.contentView = content
        let header = DragHeader(frame: NSRect(x: 0, y: 60, width: 113, height: 28))
        header.toolTip = "Drag to move the overlay"
        let label = NSTextField(labelWithString: "Hearthstone")
        label.font = .systemFont(ofSize: 12, weight: .medium)
        label.textColor = .secondaryLabelColor
        label.frame = NSRect(x: 10, y: 5, width: 100, height: 17)
        header.addSubview(label)
        content.addSubview(header)
        let settings = OverlayButton(title: "⋯", target: self, action: #selector(showSettings))
        settings.frame = NSRect(x: 114, y: 61, width: 28, height: 24)
        settings.bezelStyle = .inline; settings.toolTip = "Settings and diagnostics"
        settings.setAccessibilityLabel("Settings")
        content.addSubview(settings)
        let exit = OverlayButton(title: "Quit", target: self, action: #selector(quitApp))
        exit.frame = NSRect(x: 142, y: 61, width: 40, height: 24)
        exit.bezelStyle = .inline; exit.toolTip = "Quit the app and its helper"
        content.addSubview(exit)
        overlayButton = OverlayButton(title: "Reconnect", target: self, action: #selector(reset))
        overlayButton.frame = NSRect(x: 10, y: 26, width: 166, height: 32)
        overlayButton.bezelStyle = .regularSquare
        overlayButton.font = .systemFont(ofSize: 14, weight: .semibold)
        overlayButton.setAccessibilityLabel("Reconnect")
        content.addSubview(overlayButton)
        overlayStatus.frame = NSRect(x: 10, y: 5, width: 166, height: 16)
        overlayStatus.font = .systemFont(ofSize: 11)
        overlayStatus.textColor = .secondaryLabelColor
        overlayStatus.lineBreakMode = .byTruncatingTail
        content.addSubview(overlayStatus)
        let visible = NSScreen.main?.visibleFrame ?? NSRect(x: 0, y: 0, width: 1000, height: 700)
        let fallback = NSPoint(x: visible.maxX - bounds.width - 16, y: visible.minY + 16)
        let saved = UserDefaults.standard.string(forKey: "overlayOrigin").map(NSPointFromString) ?? fallback
        overlay.setFrameOrigin(saved)
        clampOverlay()
        overlay.delegate = self
        overlay.orderFrontRegardless()
        NotificationCenter.default.addObserver(self, selector: #selector(clampOverlay),
            name: NSApplication.didChangeScreenParametersNotification, object: nil)
    }
    @objc private func clampOverlay() {
        guard let overlay = overlay else { return }
        let frame = overlay.frame
        let screen = NSScreen.screens.max { a, b in
            let x = a.visibleFrame.intersection(frame), y = b.visibleFrame.intersection(frame)
            return (x.isNull ? 0 : x.width * x.height) < (y.isNull ? 0 : y.width * y.height)
        } ?? NSScreen.main
        guard let bounds = screen?.visibleFrame else { return }
        overlay.setFrameOrigin(NSPoint(x: max(bounds.minX, min(frame.minX, bounds.maxX - frame.width)),
            y: max(bounds.minY, min(frame.minY, bounds.maxY - frame.height))))
    }
    func windowDidMove(_ notification: Notification) {
        guard let panel = notification.object as? OverlayPanel else { return }
        UserDefaults.standard.set(NSStringFromPoint(panel.frame.origin), forKey: "overlayOrigin")
    }
    @objc private func showSettings() {
        window.makeKeyAndOrderFront(nil); NSApp.activate(ignoringOtherApps: true)
    }
    @objc private func toggleOverlay() {
        if overlay.isVisible { overlay.orderOut(nil) }
        else { clampOverlay(); overlay.orderFrontRegardless() }
    }
    @objc private func overlayOnly() {
        UserDefaults.standard.set(path.stringValue, forKey: "gamePath")
        window.orderOut(nil); clampOverlay(); overlay.orderFrontRegardless()
        // Return keyboard focus to the previous app when settings are dismissed.
        NSApp.hide(nil)
        NSApp.unhideWithoutActivation()
    }
    private func addRow(_ row: NSStackView, to stack: NSStackView) {
        row.spacing = 8
        stack.addArrangedSubview(row)
        row.widthAnchor.constraint(equalTo: stack.widthAnchor).isActive = true
    }
    private func button(_ title: String, _ action: Selector) -> NSButton {
        let b = NSButton(title: title, target: self, action: action); buttons.append(b); return b
    }
    @objc private func choose() {
        let panel = NSOpenPanel(); panel.canChooseDirectories = false; panel.canChooseFiles = true
        panel.allowedContentTypes = [.applicationBundle]; panel.treatsFilePackagesAsDirectories = false
        if panel.runModal() == .OK, let url = panel.url { path.stringValue = url.path }
    }
    @objc private func diagnose() { run(["--app", path.stringValue, "--list"], elevated: false) }
    @objc private func reset() {
        guard !busy else { return }
        guard sessionReady else {
            output.string = "Click Authorize Session in Settings before reconnecting."
            overlayStatus.stringValue = "Authorize in Settings"; return
        }
        guard FileManager.default.isExecutableFile(atPath: path.stringValue + "/Contents/MacOS/Hearthstone") else {
            output.string = "Choose your installed Hearthstone.app in Settings."
            overlayStatus.stringValue = "Choose the game in Settings"
            return
        }
        var args = ["--app", path.stringValue, "--reset"]
        let value = port.stringValue.trimmingCharacters(in: .whitespacesAndNewlines)
        if !value.isEmpty {
            guard let p = UInt16(value), p > 0 else {
                output.string = "Enter a port from 1 to 65535."; overlayStatus.stringValue = "Check the local port"; return
            }
            args += ["--local-port", value]
        }
        run(args, elevated: true)
    }
    @objc private func test() { run(["--self-test"], elevated: true) }
    @objc private func quitApp() { NSApp.terminate(nil) }
    private func controls(busy: Bool) {
        self.busy = busy
        buttons.forEach { $0.isEnabled = !busy }
        path.isEnabled = !busy; port.isEnabled = !busy
        overlayButton.isEnabled = !busy && sessionReady
        overlayButton.title = busy ? "Working…" : "Reconnect"
        authorizeButton.isEnabled = !busy && !sessionReady
        authorizeButton.title = sessionReady ? "Session Authorized" : "Authorize Session…"
    }
    @objc private func authorizeSession() {
        guard !busy, !sessionReady else { return }
        guard let helper = Bundle.main.path(forResource: "hsreconnect", ofType: nil) else {
            output.string = "The app bundle is missing the hsreconnect helper."; return
        }
        session?.stop()
        let client = SessionClient(); session = client
        controls(busy: true)
        overlayStatus.stringValue = "Waiting for approval"
        output.string = "Approve the macOS administrator prompt to enable Reconnect and Local Test."
        worker.async {
            var message: String; var ready = false
            do {
                try client.start(helper: helper)
                // Exercise the same persistent command channel used by reconnect.
                let (code, response) = try client.request(["PING"])
                guard code == 0, response == "READY 1" else { throw SessionFailure(message: "The helper is not ready.") }
                ready = true
                message = "Session authorized. Run Local Test or choose Hearthstone.app.\nAuthorization ends when you quit."
            } catch { client.stop(); message = error.localizedDescription }
            let result = message, connected = ready
            DispatchQueue.main.async {
                self.sessionReady = connected
                self.output.string = result
                self.overlayStatus.stringValue = connected ? "Ready" : "Authorize in Settings"
                self.controls(busy: false)
            }
        }
    }
    private func run(_ args: [String], elevated: Bool) {
        guard !busy else { return }
        guard let helper = Bundle.main.path(forResource: "hsreconnect", ofType: nil) else {
            output.string = "The app bundle is missing the hsreconnect helper."; return
        }
        if elevated && !sessionReady {
            output.string = "Click Authorize Session in Settings first."
            overlayStatus.stringValue = "Authorize in Settings"; return
        }
        UserDefaults.standard.set(path.stringValue, forKey: "gamePath")
        controls(busy: true)
        overlayStatus.stringValue = elevated ? "Working…" : "Checking…"
        output.string = elevated ? "The helper is running the command…" : "Checking Hearthstone connections…"
        let client = session
        worker.async {
            var message: String
            var success = false, channelFailed = false
            do {
                let code: Int32
                if elevated {
                    guard let client = client else { throw SessionFailure(message: "The helper is disconnected.") }
                    let request: [String]
                    if args == ["--self-test"] { request = ["SELFTEST"] }
                    else {
                        guard let appIndex = args.firstIndex(of: "--app"), appIndex + 1 < args.count else {
                            throw SessionFailure(message: "No game path was provided.")
                        }
                        let portIndex = args.firstIndex(of: "--local-port")
                        request = ["RESET", args[appIndex + 1], portIndex.map { args[$0 + 1] } ?? ""]
                    }
                    (code, message) = try client.request(request)
                } else {
                    let process = Process(); let pipe = Pipe()
                    process.standardOutput = pipe; process.standardError = pipe
                    process.executableURL = URL(fileURLWithPath: helper); process.arguments = args
                    try process.run()
                    let data = pipe.fileHandleForReading.readDataToEndOfFile(); process.waitUntilExit()
                    message = String(data: data, encoding: .utf8) ?? "Could not read the helper output."
                    code = process.terminationStatus
                }
                message += "\nExit code: \(code)"; success = code == 0
            } catch {
                message = error.localizedDescription
                if elevated { client?.stop(); channelFailed = true }
            }
            let result = message
            let completed = success, disconnected = channelFailed
            DispatchQueue.main.async {
                self.output.string = result
                if disconnected { self.sessionReady = false }
                self.controls(busy: false)
                self.overlayStatus.stringValue = completed ?
                    (args.contains("--reset") ? "Connection reset" : "Check complete") : "See details in Settings"
                self.overlayStatus.toolTip = result
            }
        }
    }
    func applicationWillTerminate(_ notification: Notification) {
        session?.stop()
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { false }
    func applicationShouldHandleReopen(_ sender: NSApplication, hasVisibleWindows flag: Bool) -> Bool {
        showSettings(); return true
    }
}
@main
struct ReconnectApplication {
    static func main() {
        let application = NSApplication.shared
        let delegate = AppDelegate()
        application.delegate = delegate
        application.setActivationPolicy(.regular)
        application.run()
        withExtendedLifetime(delegate) {}
    }
}

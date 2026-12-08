import Foundation
import Darwin

struct SessionFailure: LocalizedError {
    let message: String
    var errorDescription: String? { message }
}

// Used on one background queue. stop() may run on the main thread: it shuts
// down the connection, but never closes a descriptor while an I/O uses it.
final class SessionClient {
    private let lock = NSLock()
    private var channel: Int32 = -1
    private var stopped = false
    private var authorization: Process?

    private func checkRunning() throws {
        lock.lock(); let cancelled = stopped; lock.unlock()
        if cancelled { throw SessionFailure(message: "The session is closed.") }
    }
    func stop() {
        lock.lock(); defer { lock.unlock() }
        stopped = true
        if channel >= 0 { _ = shutdown(channel, SHUT_RDWR) }
        if let process = authorization, process.isRunning { process.terminate() }
    }
    deinit { if channel >= 0 { close(channel) } }

    private func wait(_ fd: Int32, event: Int16, deadline: Date) throws {
        while Date() < deadline {
            try checkRunning()
            var ready = pollfd(fd: fd, events: event, revents: 0)
            let result = poll(&ready, 1, 100)
            if result > 0 { return }
            if result < 0 && errno != EINTR { throw SessionFailure(message: "Helper connection failed.") }
        }
        throw SessionFailure(message: "The helper timed out. Authorize a new session in Settings.")
    }
    private func read(_ fd: Int32, count: Int, deadline: Date) throws -> Data {
        var data = Data(count: count)
        try data.withUnsafeMutableBytes { raw in
            var offset = 0
            while offset < count {
                try wait(fd, event: Int16(POLLIN), deadline: deadline)
                let n = recv(fd, raw.baseAddress!.advanced(by: offset), count - offset, MSG_DONTWAIT)
                if n < 0 && (errno == EINTR || errno == EAGAIN) { continue }
                guard n > 0 else { throw SessionFailure(message: "The helper disconnected. Authorize a new session in Settings.") }
                offset += n
            }
        }
        return data
    }
    private func response(_ fd: Int32, deadline: Date) throws -> (Int32, String) {
        let header = [UInt8](try read(fd, count: 8, deadline: deadline))
        func number(_ offset: Int) -> UInt32 {
            header[offset..<offset + 4].reduce(UInt32(0)) { ($0 << 8) | UInt32($1) }
        }
        let code = number(0), length = number(4)
        guard length <= 262144, code <= 2 else { throw SessionFailure(message: "Invalid helper response.") }
        let body = try read(fd, count: Int(length), deadline: deadline)
        guard let message = String(data: body, encoding: .utf8) else { throw SessionFailure(message: "The helper response is not valid UTF-8.") }
        return (Int32(code), message)
    }
    func start(helper: String) throws {
        try checkRunning()
        let directory = "/private/tmp/hsr-" + UUID().uuidString
        guard mkdir(directory, 0o700) == 0 else { throw SessionFailure(message: "Could not create the session directory.") }
        let socketPath = directory + "/channel"
        defer { unlink(socketPath); rmdir(directory) }
        let listener = socket(AF_UNIX, SOCK_STREAM, 0)
        guard listener >= 0 else { throw SessionFailure(message: "Could not create the session socket.") }
        defer { close(listener) }
        _ = fcntl(listener, F_SETFD, FD_CLOEXEC)
        _ = fcntl(listener, F_SETFL, O_NONBLOCK)
        var address = sockaddr_un()
        address.sun_family = sa_family_t(AF_UNIX)
        address.sun_len = UInt8(MemoryLayout<sockaddr_un>.size)
        let bytes = Array(socketPath.utf8) + [0]
        guard bytes.count <= MemoryLayout.size(ofValue: address.sun_path) else {
            throw SessionFailure(message: "The session socket path is too long.")
        }
        withUnsafeMutableBytes(of: &address.sun_path) { $0.copyBytes(from: bytes) }
        let bound = withUnsafePointer(to: &address) {
            $0.withMemoryRebound(to: sockaddr.self, capacity: 1) { bind(listener, $0, socklen_t(MemoryLayout<sockaddr_un>.size)) }
        }
        guard bound == 0, chmod(socketPath, 0o600) == 0, listen(listener, 4) == 0 else {
            throw SessionFailure(message: "Could not open the local session socket.")
        }
        func shellQuote(_ text: String) -> String { "'" + text.replacingOccurrences(of: "'", with: "'\\''") + "'" }
        let command = [helper, "--session", socketPath, "--parent", String(getpid())]
            .map(shellQuote).joined(separator: " ") + " </dev/null >/dev/null 2>&1 & echo $!"
        let literal = command.replacingOccurrences(of: "\\", with: "\\\\").replacingOccurrences(of: "\"", with: "\\\"")
        let process = Process(); let pipe = Pipe()
        process.executableURL = URL(fileURLWithPath: "/usr/bin/osascript")
        process.arguments = ["-e", "do shell script \"\(literal)\" with administrator privileges"]
        process.standardOutput = pipe; process.standardError = pipe
        lock.lock()
        if stopped { lock.unlock(); throw SessionFailure(message: "The session is closed.") }
        authorization = process
        do { try process.run(); lock.unlock() } catch { authorization = nil; lock.unlock(); throw error }
        let data = pipe.fileHandleForReading.readDataToEndOfFile(); process.waitUntilExit()
        lock.lock(); authorization = nil; lock.unlock()
        try checkRunning()
        let message = String(data: data, encoding: .utf8) ?? ""
        guard process.terminationStatus == 0,
              let helperPID = Int32(message.trimmingCharacters(in: .whitespacesAndNewlines)), helperPID > 1 else {
            throw SessionFailure(message: "Session authorization failed.\n" + message)
        }
        let deadline = Date().addingTimeInterval(10)
        while true {
            try wait(listener, event: Int16(POLLIN), deadline: deadline)
            let fd = accept(listener, nil, nil)
            if fd < 0 && (errno == EINTR || errno == EAGAIN) { continue }
            guard fd >= 0 else { throw SessionFailure(message: "Could not connect to the helper.") }
            _ = fcntl(fd, F_SETFD, FD_CLOEXEC)
            var uid: uid_t = 0, gid: gid_t = 0, peer: pid_t = 0
            var size = socklen_t(MemoryLayout<pid_t>.size)
            guard getpeereid(fd, &uid, &gid) == 0, uid == 0,
                  getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &peer, &size) == 0, peer == helperPID else {
                close(fd); continue
            }
            var on: Int32 = 1
            _ = setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &on, socklen_t(MemoryLayout<Int32>.size))
            lock.lock()
            if stopped { lock.unlock(); close(fd); throw SessionFailure(message: "The session is closed.") }
            channel = fd; lock.unlock()
            let (code, greeting) = try response(fd, deadline: deadline)
            guard code == 0, greeting == "READY 1" else { throw SessionFailure(message: "Unsupported helper version.") }
            return
        }
    }
    func request(_ fields: [String]) throws -> (Int32, String) {
        try checkRunning()
        lock.lock(); let fd = channel; lock.unlock()
        guard fd >= 0 else { throw SessionFailure(message: "Authorize a session in Settings first.") }
        guard (1...3).contains(fields.count), fields.allSatisfy({ $0.utf8.count <= 4096 && !$0.contains("\0") }),
              fields.reduce(0, { $0 + $1.utf8.count }) <= 8192 else { throw SessionFailure(message: "The command is too large.") }
        var data = Data()
        func appendNumber(_ value: UInt32) {
            var number = value.bigEndian
            withUnsafeBytes(of: &number) { data.append(contentsOf: $0) }
        }
        appendNumber(UInt32(fields.count))
        for field in fields { appendNumber(UInt32(field.utf8.count)); data.append(contentsOf: field.utf8) }
        let deadline = Date().addingTimeInterval(20)
        try data.withUnsafeBytes { raw in
            var offset = 0
            while offset < data.count {
                try wait(fd, event: Int16(POLLOUT), deadline: deadline)
                let n = send(fd, raw.baseAddress!.advanced(by: offset), data.count - offset, MSG_DONTWAIT)
                if n < 0 && (errno == EINTR || errno == EAGAIN) { continue }
                guard n > 0 else { throw SessionFailure(message: "The helper connection is closed.") }
                offset += n
            }
        }
        return try response(fd, deadline: deadline)
    }
}

// Exercise the actual production request dispatcher and peer authentication.
#define main helper_main
#include "../src/main.cpp"
#undef main
#include <cassert>

static void request(int fd, const std::vector<std::string>& fields) {
    auto deadline = Clock::now() + 2s;
    session::writeNumber(fd, uint32_t(fields.size()), deadline);
    for (auto field : fields) {
        session::writeNumber(fd, uint32_t(field.size()), deadline);
        session::transfer(fd, field.data(), field.size(), true, deadline);
    }
}
static std::pair<uint32_t, std::string> response(int fd) {
    auto deadline = Clock::now() + 2s;
    auto code = session::readNumber(fd, deadline), count = session::readNumber(fd, deadline);
    assert(count <= 262144);
    std::string text(count, '\0'); session::transfer(fd, text.data(), count, false, deadline);
    return {code, text};
}
template<class F> static void rejects(F&& operation) {
    bool rejected = false;
    try { operation(); } catch (const std::exception&) { rejected = true; }
    assert(rejected);
}
int main() {
    signal(SIGPIPE, SIG_IGN);
    char directory[] = "/private/tmp/hsr-test-XXXXXX";
    assert(mkdtemp(directory));
    std::string socketPath = std::string(directory) + "/socket";
    FD listener(socket(AF_UNIX, SOCK_STREAM, 0));
    sockaddr_un addr{}; addr.sun_len = sizeof(addr); addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);
    assert(bind(listener.n, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    assert(listen(listener.n, 1) == 0);
    FD client(socket(AF_UNIX, SOCK_STREAM, 0));
    assert(connect(client.n, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    FD server(accept(listener.n, nullptr, nullptr)); assert(server.n >= 0);
    verifyPeer(server.n, getpid(), getuid());
    rejects([&] { verifyPeer(server.n, getpid() + 1, getuid()); });
    rejects([&] { verifyPeer(server.n, getpid(), getuid() + 1); });
    const auto identity = processInfo(getpid());
    checkSessionOwner(server.n, getpid(), identity, processPath(getpid()));
    auto reusedPID = identity; ++reusedPID.pbi_start_tvsec;
    rejects([&] { checkSessionOwner(server.n, getpid(), reusedPID, processPath(getpid())); });
    rejects([&] { checkSessionOwner(server.n, getpid(), identity, "/wrong/executable"); });
    unlink(socketPath.c_str()); rmdir(directory);
    std::thread worker([&] {
        while (dispatchSessionRequest(server.n, session::readRequest(server.n))) {}
    });
    for (int i = 0; i < 3; ++i) {
        request(client.n, {"PING"}); const auto result = response(client.n);
        assert(result.first == 0 && result.second == "READY 1");
    }
    request(client.n, {"RUN", "/bin/sh", "id"}); assert(response(client.n).first == 1);
    request(client.n, {"RESET", "/does-not-exist/Hearthstone.app", ""});
    auto missing = response(client.n); assert(missing.first == 1 && missing.second.find("executable not found") != std::string::npos);
    request(client.n, {"PING"}); assert(response(client.n).first == 0); // Error didn't end the session.
    request(client.n, {"QUIT"}); worker.join();
    shutdown(client.n, SHUT_RDWR);
    rejects([&] { checkSessionOwner(server.n, getpid(), identity, processPath(getpid())); });
    // Length abuse is rejected before allocation; partial/disconnected frames fail.
    for (int mode = 0; mode < 4; ++mode) {
        int pair[2]; assert(socketpair(AF_UNIX, SOCK_STREAM, 0, pair) == 0);
        FD a(pair[0]), b(pair[1]);
        auto deadline = Clock::now() + 1s;
        session::writeNumber(a.n, mode == 0 ? 99 : 1, deadline);
        if (mode == 1) session::writeNumber(a.n, UINT32_MAX, deadline);
        if (mode == 2) {
            session::writeNumber(a.n, 1, deadline);
            char zero = 0; session::transfer(a.n, &zero, 1, true, deadline);
        }
        if (mode == 3) shutdown(a.n, SHUT_RDWR);
        rejects([&] { session::readRequest(b.n); });
    }
    std::cout << "PASS: peer PID/UID, process identity, owner disconnect, repeated requests, command whitelist, error recovery, QUIT, malformed frames\n";
}

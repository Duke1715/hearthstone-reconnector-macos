#include "Packet.h"
#include "SessionProtocol.h"
#include "GameLog.h"
#include <pwd.h>
#include <libproc.h>
#include <sys/proc_info.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <fcntl.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <unistd.h>
#include <poll.h>
#include <signal.h>
#include <limits.h>
#include <chrono>
#include <thread>
#include <iostream>
#include <vector>
#include <string>
#include <stdexcept>
#include <algorithm>
#include <functional>
#include <sstream>
#include <optional>

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
static std::function<void()> checkSession = [] {};
static std::optional<uid_t> sessionUser;
static void require(bool ok, const std::string& message) {
    if (!ok) throw std::runtime_error(message);
}
static std::string systemError(const std::string& s) { return s + ": " + strerror(errno); }
struct FD {
    int n = -1;
    explicit FD(int value) : n(value) {}
    ~FD() { if (n >= 0) close(n); }
    FD(const FD&) = delete;
    FD& operator=(const FD&) = delete;
};
static std::string address(uint32_t a) {
    char buf[INET_ADDRSTRLEN]{}; inet_ntop(AF_INET, &a, buf, sizeof(buf)); return buf;
}
static std::string processPath(pid_t pid) {
    char buf[PROC_PIDPATHINFO_MAXSIZE]{};
    if (proc_pidpath(pid, buf, sizeof(buf)) <= 0) return {};
    return buf;
}
static proc_bsdinfo processInfo(pid_t pid) {
    proc_bsdinfo info{};
    require(proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) == sizeof(info),
            "Could not read the process identity.");
    return info;
}
struct Target {
    pid_t pid; int fd; uint64_t socket, generation;
    uint64_t startSec, startUsec;
    std::string path;
    packet::Tuple tuple;
};
static std::vector<Target> connections(pid_t pid) {
    const auto info = processInfo(pid);
    const auto path = processPath(pid);
    require(!path.empty(), "Could not verify the process path.");
    int bytes = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, nullptr, 0);
    require(bytes > 0, "Could not list the process sockets.");
    std::vector<proc_fdinfo> fds(size_t(bytes) / sizeof(proc_fdinfo) + 128);
    bytes = proc_pidinfo(pid, PROC_PIDLISTFDS, 0, fds.data(), int(fds.size() * sizeof(proc_fdinfo)));
    require(bytes > 0 && size_t(bytes) < fds.size() * sizeof(proc_fdinfo), "The socket list is incomplete. Try again.");
    std::vector<Target> result;
    for (size_t i = 0; i < size_t(bytes) / sizeof(proc_fdinfo); ++i) {
        if (fds[i].proc_fdtype != PROX_FDTYPE_SOCKET) continue;
        socket_fdinfo s{};
        if (proc_pidfdinfo(pid, fds[i].proc_fd, PROC_PIDFDSOCKETINFO, &s, sizeof(s)) != sizeof(s)) continue;
        const auto& tcp = s.psi.soi_proto.pri_tcp;
        const auto& ip = tcp.tcpsi_ini;
        if (s.psi.soi_kind != SOCKINFO_TCP || s.psi.soi_family != AF_INET ||
            tcp.tcpsi_state != TSI_S_ESTABLISHED || !(ip.insi_vflag & INI_IPV4)) continue;
        result.push_back({pid, int(fds[i].proc_fd), s.psi.soi_so, ip.insi_gencnt,
            info.pbi_start_tvsec, info.pbi_start_tvusec, path,
            {ip.insi_laddr.ina_46.i46a_addr4.s_addr, ip.insi_faddr.ina_46.i46a_addr4.s_addr,
             ntohs(uint16_t(ip.insi_lport)), ntohs(uint16_t(ip.insi_fport))}});
    }
    return result;
}
static bool same(const Target& a, const Target& b) {
    return a.pid == b.pid && a.fd == b.fd && a.socket == b.socket && a.generation == b.generation &&
        a.startSec == b.startSec && a.startUsec == b.startUsec && a.path == b.path &&
        a.tuple.local == b.tuple.local && a.tuple.remote == b.tuple.remote &&
        a.tuple.localPort == b.tuple.localPort && a.tuple.remotePort == b.tuple.remotePort;
}
// A failed inspection must never be reported as a successful disconnect.
static bool established(const Target& target) {
    auto current = connections(target.pid);
    return std::any_of(current.begin(), current.end(), [&](const Target& t) { return same(t, target); });
}
static std::string describe(const Target& t) {
    return "PID=" + std::to_string(t.pid) + " fd=" + std::to_string(t.fd) + " " +
        address(t.tuple.local) + ":" + std::to_string(t.tuple.localPort) + " -> " +
        address(t.tuple.remote) + ":" + std::to_string(t.tuple.remotePort);
}
static std::string interfaceFor(uint32_t local) {
    ifaddrs* list = nullptr;
    require(getifaddrs(&list) == 0, systemError("getifaddrs"));
    std::string result;
    for (auto* p = list; p; p = p->ifa_next) {
        if (p->ifa_addr && p->ifa_addr->sa_family == AF_INET &&
            reinterpret_cast<sockaddr_in*>(p->ifa_addr)->sin_addr.s_addr == local) {
            result = p->ifa_name; break;
        }
    }
    freeifaddrs(list);
    require(!result.empty(), "The local address is no longer assigned to a network interface.");
    return result;
}
class Capture {
    pcap_t* p = nullptr;
public:
    explicit Capture(const Target& target) {
        char err[PCAP_ERRBUF_SIZE]{};
        const auto interface = interfaceFor(target.tuple.local);
        p = pcap_create(interface.c_str(), err);
        require(p != nullptr, err);
        try {
            require(pcap_set_snaplen(p, 160) == 0 && pcap_set_promisc(p, 0) == 0 &&
                pcap_set_timeout(p, 50) == 0 && pcap_set_immediate_mode(p, 1) == 0,
                "Could not configure header capture.");
            require(pcap_activate(p) >= 0, std::string("pcap: ") + pcap_geterr(p));
            const int link = pcap_datalink(p);
            require(link == DLT_EN10MB || link == DLT_NULL || link == DLT_LOOP || link == DLT_RAW,
                    "Unsupported interface type: " + std::to_string(link));
            const auto& t = target.tuple;
            std::string filter = "ip and tcp and src host " + address(t.local) + " and dst host " +
                address(t.remote) + " and src port " + std::to_string(t.localPort) +
                " and dst port " + std::to_string(t.remotePort);
            bpf_program program{};
            require(pcap_compile(p, &program, filter.c_str(), 1, PCAP_NETMASK_UNKNOWN) == 0, pcap_geterr(p));
            const int rc = pcap_setfilter(p, &program); pcap_freecode(&program);
            require(rc == 0, pcap_geterr(p));
            require(pcap_setnonblock(p, 1, err) == 0, err);
            std::cout << "Interface: " << interface << "; waiting for a fresh ACK (up to 8 seconds)." << std::endl;
        } catch (...) { pcap_close(p); p = nullptr; throw; }
    }
    ~Capture() { if (p) pcap_close(p); }
    uint32_t nextAck(const Target& target) {
        const auto deadline = Clock::now() + 8s;
        while (Clock::now() < deadline) {
            checkSession();
            pcap_pkthdr* h = nullptr; const u_char* data = nullptr;
            const int rc = pcap_next_ex(p, &h, &data);
            require(rc >= 0, std::string("pcap: ") + pcap_geterr(p));
            if (rc == 1) {
                timeval now{}; gettimeofday(&now, nullptr);
                const int64_t age = (int64_t(now.tv_sec) - h->ts.tv_sec) * 1000000 + now.tv_usec - h->ts.tv_usec;
                if (age >= 0 && age < 250000) {
                    if (auto ack = packet::ack(data, h->caplen, pcap_datalink(p), target.tuple)) return *ack;
                }
            } else std::this_thread::sleep_for(5ms);
        }
        throw std::runtime_error("No fresh ACK arrived. Try again while the game is active.");
    }
};
static bool resetOne(const Target& target, Capture& capture) {
    FD raw(socket(AF_INET, SOCK_RAW, IPPROTO_TCP));
    require(raw.n >= 0, systemError("raw socket (requires sudo)"));
    int on = 1;
    require(setsockopt(raw.n, IPPROTO_IP, IP_HDRINCL, &on, sizeof(on)) == 0, systemError("IP_HDRINCL"));
    const unsigned loopback = if_nametoindex("lo0");
    require(loopback != 0 && setsockopt(raw.n, IPPROTO_IP, IP_BOUND_IF, &loopback, sizeof(loopback)) == 0,
            systemError("Bind RST to lo0"));
    const auto sequence = capture.nextAck(target);
    require(established(target), "The process or connection changed. Reset canceled.");
    // Verify that the destination is still local. Never emit a reset toward the server.
    interfaceFor(target.tuple.local);
    checkSession();
    auto bytes = packet::reset(target.tuple, sequence);
    uint16_t length = uint16_t(bytes.size());
    std::memcpy(bytes.data() + 2, &length, 2); // Darwin IP_HDRINCL ABI, not wire order.
    bytes[10] = bytes[11] = 0; // Kernel computes the IPv4 checksum.
    sockaddr_in destination{};
    destination.sin_len = sizeof(destination); destination.sin_family = AF_INET;
    destination.sin_addr.s_addr = target.tuple.local;
    require(sendto(raw.n, bytes.data(), bytes.size(), 0, reinterpret_cast<sockaddr*>(&destination),
                   sizeof(destination)) == ssize_t(bytes.size()), systemError("sendto"));
    std::cout << "Sent one local RST. Checking the original socket…" << std::endl;
    const auto deadline = Clock::now() + 2s;
    while (Clock::now() < deadline) {
        if (!established(target)) {
            std::cout << "The original socket left ESTABLISHED. Check in Hearthstone whether you return to the match." << std::endl;
            return true;
        }
        std::this_thread::sleep_for(40ms);
    }
    std::cout << "Reset unconfirmed: the original socket is still ESTABLISHED." << std::endl;
    return false;
}
static int selfTest(bool inject = true) {
    require(!inject || geteuid() == 0, "--self-test requires sudo (BPF and a raw socket).");
    FD listener(socket(AF_INET, SOCK_STREAM, 0));
    sockaddr_in a{}; a.sin_len = sizeof(a); a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    require(bind(listener.n, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0 && listen(listener.n, 2) == 0,
            systemError("test listener"));
    socklen_t len = sizeof(a);
    require(getsockname(listener.n, reinterpret_cast<sockaddr*>(&a), &len) == 0, "getsockname");
    FD first(socket(AF_INET, SOCK_STREAM, 0)), second(socket(AF_INET, SOCK_STREAM, 0));
    require(connect(first.n, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0, "first connect");
    FD serverFirst(accept(listener.n, nullptr, nullptr));
    require(connect(second.n, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0, "second connect");
    FD serverSecond(accept(listener.n, nullptr, nullptr));
    require(serverFirst.n >= 0 && serverSecond.n >= 0, "accept");
    auto rows = connections(getpid());
    auto find = [&](int fd) {
        auto it = std::find_if(rows.begin(), rows.end(), [&](const Target& t) { return t.fd == fd; });
        require(it != rows.end(), "test socket not found"); return *it;
    };
    const auto target = find(first.n), control = find(second.n);
    require(target.socket != control.socket && target.tuple.localPort != control.tuple.localPort,
            "FAIL: Could not distinguish the two sockets.");
    if (!inject) {
        require(established(target) && established(control), "FAIL: Socket recheck failed.");
        require(shutdown(first.n, SHUT_RDWR) == 0, "test shutdown");
        require(!established(target) && established(control), "FAIL: Could not identify the closed socket.");
        std::cout << "PASS: libproc distinguished two sockets and detected one closing after shutdown." << std::endl;
        return 0;
    }
    Capture capture(target);
    require(send(first.n, "probe", 5, 0) == 5, "test send");
    require(resetOne(target, capture), "FAIL: The selected socket stayed open.");
    require(established(control), "FAIL: The control socket changed.");
    require(send(second.n, "ok", 2, 0) == 2, "control send");
    pollfd ready{serverSecond.n, POLLIN, 0};
    require(poll(&ready, 1, 1000) == 1, "control timeout");
    char data[2]{};
    require(recv(serverSecond.n, data, 2, MSG_WAITALL) == 2 && std::string(data, 2) == "ok", "control receive");
    pollfd closed{first.n, POLLIN, 0};
    require(poll(&closed, 1, 1000) == 1, "reset socket timeout");
    char byte{};
    errno = 0;
    require(recv(first.n, &byte, 1, 0) == -1 && errno == ECONNRESET, "FAIL: The selected socket did not report ECONNRESET.");
    std::cout << "PASS: The selected socket reported ECONNRESET. The second connection still transfers data." << std::endl;
    return 0;
}
static unsigned port(const std::string& s) {
    require(!s.empty() && s.find_first_not_of("0123456789") == std::string::npos, "Invalid port.");
    const auto value = std::stoul(s); require(value > 0 && value <= 65535, "Invalid port."); return unsigned(value);
}
static int runCommand(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    try {
        std::string app = "/Applications/Hearthstone/Hearthstone.app", remote;
        unsigned localPort = 0; bool reset = false, list = false;
        if (argc == 2 && std::string(argv[1]) == "--self-test") return selfTest();
        if (argc == 2 && std::string(argv[1]) == "--inspect-test") return selfTest(false);
        for (int i = 1; i < argc; ++i) {
            std::string arg = argv[i];
            if (arg == "--reset") reset = true;
            else if (arg == "--list") list = true;
            else if ((arg == "--app" || arg == "--local-port" || arg == "--remote") && i + 1 < argc) {
                std::string value = argv[++i];
                if (arg == "--app") app = value;
                else if (arg == "--remote") remote = value;
                else localPort = port(value);
            } else if (arg == "--help") {
                std::cout << "hsreconnect [--app /path/Hearthstone.app] [--list | --reset]\n"
                    "  [--local-port N] [--remote IPv4:port]\n"
                    "Without --reset, the tool runs diagnostics. Automatic selection uses the current game log or the sole candidate on port 1119.\n"
                    "sudo hsreconnect --self-test: test with two local loopback connections.\n";
                return 0;
            } else throw std::runtime_error("Unknown option or missing value: " + arg);
        }
        require(!(list && reset), "Use either --list or --reset.");
        require(app.size() >= 16 && app.substr(app.size() - 16) == "/Hearthstone.app", "Choose Hearthstone.app.");
        char resolved[PATH_MAX]{};
        require(realpath((app + "/Contents/MacOS/Hearthstone").c_str(), resolved) != nullptr,
                "Hearthstone executable not found. Use --app /path/to/Hearthstone.app.");
        std::vector<pid_t> pids(4096);
        int size = proc_listallpids(pids.data(), int(pids.size() * sizeof(pid_t)));
        require(size > 0 && size < int(pids.size()), "Could not read the full process list.");
        std::vector<pid_t> matches;
        for (int i = 0; i < size; ++i) if (pids[i] > 0 && processPath(pids[i]) == resolved) matches.push_back(pids[i]);
        require(matches.size() == 1, matches.empty() ? "Hearthstone is not running from the selected path." : "Multiple matching game processes are running.");
        require(!sessionUser || processInfo(matches.front()).pbi_uid == *sessionUser,
                "The game process belongs to another user.");
        auto rows = connections(matches.front());
        std::cout << "Hearthstone: " << resolved << "\nEstablished IPv4 TCP connections: " << rows.size() << std::endl;
        for (const auto& t : rows) std::cout << "  " << describe(t) << std::endl;
        const auto gameIdentity = processInfo(matches.front());
        const auto bundle = std::filesystem::path(resolved).parent_path().parent_path().parent_path();
        std::vector<std::filesystem::path> logRoots{bundle.parent_path() / "Logs", bundle / "Contents/Resources/Logs"};
        if (auto* account = getpwuid(gameIdentity.pbi_uid))
            logRoots.push_back(std::filesystem::path(account->pw_dir) / "Library/Logs/Blizzard/Hearthstone");
        const auto log = game_log::discover(logRoots, gameIdentity.pbi_start_tvsec);
        std::cout << log.diagnostic;
        if (log.hint) std::cout << "Server from log: " << address(log.hint->address) << ":" << log.hint->port
            << "\nLog: " << log.hint->file << std::endl;
        else std::cout << (log.conflict ? "Logs disagree. Automatic selection canceled." :
            "No game server address found in the current log.") << std::endl;
        uint32_t remoteIP = 0; unsigned remotePort = 1119;
        if (!remote.empty()) {
            auto colon = remote.find(':'); require(colon != std::string::npos, "Expected IPv4:port.");
            require(inet_pton(AF_INET, remote.substr(0, colon).c_str(), &remoteIP) == 1, "Invalid IPv4 address.");
            remotePort = port(remote.substr(colon + 1));
        }
        std::vector<Target> candidates;
        const bool automatic = !localPort && remote.empty();
        for (const auto& t : rows) {
            if ((ntohl(t.tuple.remote) >> 24) == 127) continue;
            if (localPort && t.tuple.localPort != localPort) continue;
            if (!remote.empty() && (t.tuple.remote != remoteIP || t.tuple.remotePort != remotePort)) continue;
            if (automatic && log.conflict) continue;
            if (automatic && log.hint && (t.tuple.remote != log.hint->address || t.tuple.remotePort != log.hint->port)) continue;
            if (automatic && !log.hint && t.tuple.remotePort != 1119) continue;
            candidates.push_back(t);
        }
        if (list) {
            if (candidates.size() == 1) std::cout << "Auto-selected: " << describe(candidates.front())
                << (log.hint ? " (server from log)" : " (sole candidate on port 1119)") << std::endl;
            else std::cout << "Automatic selection needs a current Hearthstone.log containing the match server." << std::endl;
            return 0;
        }
        require(candidates.size() == 1, candidates.empty() ? "No matching IPv4 TCP connection found. Start a match and run Diagnose again." :
                "Multiple connections match. Use a current game log, or enter the Local Port if you know the correct connection.");
        std::cout << "Selected: " << describe(candidates.front()) << std::endl;
        if (automatic && log.hint) std::cout << "Selection method: exact match to the game server in the log." << std::endl;
        if (!reset) { std::cout << "Diagnostic mode. Use sudo and --reset to reset the connection." << std::endl; return 0; }
        require(geteuid() == 0, "Resetting requires administrator access: use sudo with --reset.");
        Capture capture(candidates.front());
        return resetOne(candidates.front(), capture) ? 0 : 2;
    } catch (const std::exception& e) { std::cerr << "Error: " << e.what() << std::endl; return 1; }
}

static void verifyPeer(int fd, pid_t expectedPID, uid_t expectedUID) {
    uid_t uid = 0; gid_t gid = 0; pid_t pid = 0; socklen_t size = sizeof(pid);
    require(getpeereid(fd, &uid, &gid) == 0 &&
        getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &size) == 0 &&
        pid == expectedPID && uid == expectedUID, "The helper connection has an unexpected owner.");
}
static bool dispatchSessionRequest(int fd, const std::vector<std::string>& request) {
    if (request == std::vector<std::string>{"QUIT"}) return false;
    if (request == std::vector<std::string>{"PING"}) {
        session::writeResponse(fd, 0, "READY 1"); return true;
    }
    std::vector<std::string> args{"hsreconnect"};
    if (request == std::vector<std::string>{"SELFTEST"}) args.push_back("--self-test");
    else if (request.size() == 3 && request[0] == "RESET") {
        args.insert(args.end(), {"--app", request[1], "--reset"});
        if (!request[2].empty()) args.insert(args.end(), {"--local-port", request[2]});
    } else {
        session::writeResponse(fd, 1, "Unknown session command."); return true;
    }
    std::vector<char*> argv;
    for (auto& arg : args) argv.push_back(arg.data());
    std::ostringstream output;
    auto* oldOut = std::cout.rdbuf(output.rdbuf());
    auto* oldErr = std::cerr.rdbuf(output.rdbuf());
    int code = runCommand(int(argv.size()), argv.data());
    std::cout.rdbuf(oldOut); std::cerr.rdbuf(oldErr);
    session::writeResponse(fd, uint32_t(code), output.str());
    return true;
}
static void checkSessionOwner(int fd, pid_t parent, const proc_bsdinfo& identity, const std::string& path) {
    const auto now = processInfo(parent);
    require(now.pbi_uid == identity.pbi_uid && now.pbi_start_tvsec == identity.pbi_start_tvsec &&
        now.pbi_start_tvusec == identity.pbi_start_tvusec && processPath(parent) == path,
        "The app exited or its identity changed.");
    char byte = 0;
    const auto result = recv(fd, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
    require(result > 0 || (result < 0 && (errno == EAGAIN || errno == EINTR)), "The app connection is closed.");
}
static int runSession(const std::string& socketPath, pid_t parent) {
    require(geteuid() == 0, "The session helper requires administrator access.");
    require(parent > 1, "Invalid app PID.");
    const auto identity = processInfo(parent);
    const auto parentPath = processPath(parent);
    const auto ownPath = processPath(getpid());
    const std::string suffix = "/Contents/Resources/hsreconnect";
    require(ownPath.size() > suffix.size() && ownPath.substr(ownPath.size() - suffix.size()) == suffix,
            "Start the session helper from the app bundle.");
    require(parentPath == ownPath.substr(0, ownPath.size() - suffix.size()) + "/Contents/MacOS/HearthstoneReconnect",
            "The client process does not match the app.");
    FD channel(socket(AF_UNIX, SOCK_STREAM, 0));
    require(channel.n >= 0, systemError("session socket"));
    fcntl(channel.n, F_SETFD, FD_CLOEXEC);
    sockaddr_un addr{}; addr.sun_family = AF_UNIX; addr.sun_len = sizeof(addr);
    require(!socketPath.empty() && socketPath.size() < sizeof(addr.sun_path), "Invalid session socket path.");
    std::memcpy(addr.sun_path, socketPath.c_str(), socketPath.size() + 1);
    require(connect(channel.n, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, systemError("session connect"));
    verifyPeer(channel.n, parent, identity.pbi_uid);
    sessionUser = identity.pbi_uid;
    checkSession = [&] {
        checkSessionOwner(channel.n, parent, identity, parentPath);
    };
    // One authenticated connection for the entire session. No listening root service,
    // filesystem writes, shell commands, or privilege configuration changes.
    session::writeResponse(channel.n, 0, "READY 1");
    for (;;) {
        checkSession();
        pollfd ready{channel.n, POLLIN, 0};
        int rc = poll(&ready, 1, 200);
        if (rc < 0 && errno == EINTR) continue;
        require(rc >= 0, "Session connection failed.");
        if (!rc) continue;
        if (!dispatchSessionRequest(channel.n, session::readRequest(channel.n))) return 0;
    }
}
int main(int argc, char** argv) {
    signal(SIGPIPE, SIG_IGN);
    if (argc == 5 && std::string(argv[1]) == "--session" && std::string(argv[3]) == "--parent") {
        try {
            const std::string value = argv[4];
            require(!value.empty() && value.find_first_not_of("0123456789") == std::string::npos, "Invalid PID.");
            long pid = std::stol(value); require(pid > 1 && pid <= INT_MAX, "Invalid PID.");
            return runSession(argv[2], pid_t(pid));
        } catch (const std::exception& e) { std::cerr << e.what() << std::endl; return 1; }
    }
    return runCommand(argc, argv);
}

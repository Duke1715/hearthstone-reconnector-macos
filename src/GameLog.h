#pragma once
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace game_log {
struct Endpoint { uint32_t address; uint16_t port; };

// Hearthstone logs contain both spellings of GotoGameServe[r]().
inline std::optional<Endpoint> parseLine(std::string_view line) {
    auto marker = line.find("Network.GotoGameServer()");
    if (marker == std::string_view::npos) marker = line.find("Network.GotoGameServe()");
    if (marker == std::string_view::npos) return std::nullopt;
    auto position = line.find("address=", marker);
    if (position == std::string_view::npos) return std::nullopt;
    position += 8;
    while (position < line.size() && line[position] == ' ') ++position;

    auto number = [&](unsigned maximumDigits, unsigned maximum, unsigned& value) {
        unsigned digits = 0;
        value = 0;
        while (position < line.size() && line[position] >= '0' && line[position] <= '9') {
            if (++digits > maximumDigits) return false;
            value = value * 10u + static_cast<unsigned>(line[position++] - '0');
        }
        return digits != 0 && value <= maximum;
    };
    unsigned octets[4]{};
    for (unsigned i = 0; i != 4; ++i) {
        if (!number(3, 255, octets[i])) return std::nullopt;
        const char separator = i == 3 ? ':' : '.';
        if (position >= line.size() || line[position++] != separator) return std::nullopt;
    }
    unsigned port = 0;
    if (!number(5, 65535, port) || port == 0) return std::nullopt;
    // Do not accept a numeric prefix of a malformed address or port token.
    if (position < line.size() && (line[position] == '.' || line[position] == ':' ||
        (line[position] >= 'A' && line[position] <= 'Z') ||
        (line[position] >= 'a' && line[position] <= 'z') || line[position] == '_')) return std::nullopt;
    return Endpoint{htonl((octets[0] << 24) | (octets[1] << 16) | (octets[2] << 8) | octets[3]), static_cast<std::uint16_t>(port)};
}

struct Hint { uint32_t address; uint16_t port; std::string file; };
struct Result { std::optional<Hint> hint; std::string diagnostic; bool conflict = false; };
inline std::optional<Hint> parse(std::string_view text, const std::string& file) {
    std::optional<Hint> last;
    size_t start = 0;
    while (start < text.size()) {
        const auto end = text.find('\n', start);
        const auto line = text.substr(start, end == text.npos ? text.size() - start : end - start);
        if (line.find("Network.GotoGameServer()") != line.npos || line.find("Network.GotoGameServe()") != line.npos) {
            // A partial or malformed newer event must not reuse an older match.
            last.reset();
            if (end != text.npos) {
                if (auto endpoint = parseLine(line)) last = Hint{endpoint->address, endpoint->port, file};
            }
        }
        if (end == text.npos) break;
        start = end + 1;
    }
    return last;
}
inline std::optional<Hint> read(const std::filesystem::path& file, uint64_t processStart) {
    int fd = open(file.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return {};
    struct Close { int fd; ~Close() { close(fd); } } closer{fd};
    struct stat s{};
    if (fstat(fd, &s) || !S_ISREG(s.st_mode) || s.st_size <= 0 ||
        s.st_birthtimespec.tv_sec < int64_t(processStart) || s.st_mtimespec.tv_sec < int64_t(processStart)) return {};
    constexpr off_t limit = 8 * 1024 * 1024;
    const off_t offset = s.st_size > limit ? s.st_size - limit : 0;
    std::string data(size_t(s.st_size - offset), '\0');
    const auto count = pread(fd, data.data(), data.size(), offset);
    if (count <= 0) return {};
    data.resize(size_t(count));
    std::string_view view(data);
    if (offset) {
        auto newline = view.find('\n');
        if (newline == view.npos) return {};
        view.remove_prefix(newline + 1);
    }
    return parse(view, file.string());
}
inline Result discover(const std::vector<std::filesystem::path>& roots, uint64_t start) {
    Result result;
    for (const auto& root : roots) {
        result.diagnostic += "Checked log directory: " + root.string() + "\n";
        struct stat rootInfo{};
        if (lstat(root.c_str(), &rootInfo) || !S_ISDIR(rootInfo.st_mode)) continue;
        std::error_code error;
        std::filesystem::directory_iterator it(root, error), end;
        std::filesystem::path newest;
        timespec latest{};
        unsigned count = 0;
        for (; !error && it != end; it.increment(error)) {
            if (++count > 8192) { result.conflict = true; break; }
            struct stat s{};
            if (lstat(it->path().c_str(), &s) || !S_ISDIR(s.st_mode)) continue;
            if (newest.empty() || s.st_birthtimespec.tv_sec > latest.tv_sec ||
                (s.st_birthtimespec.tv_sec == latest.tv_sec && s.st_birthtimespec.tv_nsec > latest.tv_nsec)) {
                newest = it->path(); latest = s.st_birthtimespec;
            }
        }
        if (error || result.conflict) { result.conflict = true; continue; }
        std::vector<std::filesystem::path> directories;
        if (!newest.empty()) directories.push_back(newest);
        directories.push_back(root);
        std::optional<Hint> found;
        for (const auto& directory : directories) {
            for (const auto* name : {"Hearthstone.log", "GameNetLogger.log"}) {
                found = read(directory / name, start);
                if (found) break;
            }
            if (found) break;
        }
        if (!found) continue;
        if (result.hint && (found->address != result.hint->address || found->port != result.hint->port))
            result.conflict = true;
        else result.hint = found;
    }
    if (result.conflict) result.hint.reset();
    return result;
}
}

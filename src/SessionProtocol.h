#pragma once
#include <sys/socket.h>
#include <poll.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace session {
using Clock = std::chrono::steady_clock;
// Every frame has one total deadline, including all its fields.
inline void transfer(int fd, void* data, size_t count, bool writing, Clock::time_point deadline) {
    auto* p = static_cast<char*>(data);
    while (count) {
        auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
        if (remaining <= 0) throw std::runtime_error("The helper connection timed out.");
        pollfd ready{fd, short(writing ? POLLOUT : POLLIN), 0};
        int rc = poll(&ready, 1, int(remaining));
        if (rc < 0 && errno == EINTR) continue;
        if (rc <= 0) throw std::runtime_error("The helper connection is unavailable.");
        ssize_t n = writing ? send(fd, p, count, MSG_DONTWAIT) : recv(fd, p, count, MSG_DONTWAIT);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) throw std::runtime_error("The app connection is closed.");
        p += n; count -= size_t(n);
    }
}
inline uint32_t readNumber(int fd, Clock::time_point deadline) {
    uint32_t value = 0; transfer(fd, &value, 4, false, deadline); return ntohl(value);
}
inline void writeNumber(int fd, uint32_t value, Clock::time_point deadline) {
    value = htonl(value); transfer(fd, &value, 4, true, deadline);
}
inline std::vector<std::string> readRequest(int fd) {
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    uint32_t count = readNumber(fd, deadline);
    if (count < 1 || count > 3) throw std::runtime_error("Invalid command field count.");
    size_t total = 0;
    std::vector<std::string> fields;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t size = readNumber(fd, deadline); total += size;
        if (size > 4096 || total > 8192) throw std::runtime_error("The command is too large.");
        std::string text(size, '\0'); transfer(fd, text.data(), size, false, deadline);
        if (text.find('\0') != std::string::npos) throw std::runtime_error("The command contains a NUL byte.");
        fields.push_back(std::move(text));
    }
    return fields;
}
inline void writeResponse(int fd, uint32_t code, std::string text) {
    if (text.size() > 262144) text = text.substr(0, 262000) + "\nOutput truncated.";
    const auto deadline = Clock::now() + std::chrono::seconds(2);
    writeNumber(fd, code, deadline); writeNumber(fd, uint32_t(text.size()), deadline);
    transfer(fd, text.data(), text.size(), true, deadline);
}
}

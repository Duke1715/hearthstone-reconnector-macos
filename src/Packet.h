#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <pcap/pcap.h>
#include <netinet/in.h>

namespace packet {
struct Tuple {
    uint32_t local, remote; // Network byte order.
    uint16_t localPort, remotePort; // Host byte order.
};
inline uint16_t u16(const uint8_t* p) { return uint16_t(p[0]) << 8 | p[1]; }
inline uint32_t u32(const uint8_t* p) {
    return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3];
}
inline void put16(uint8_t* p, uint16_t x) { p[0] = x >> 8; p[1] = x; }
inline void put32(uint8_t* p, uint32_t x) {
    p[0] = x >> 24; p[1] = x >> 16; p[2] = x >> 8; p[3] = x;
}
inline uint16_t checksum(const uint8_t* p, size_t n) {
    uint32_t sum = 0;
    while (n >= 2) { sum += u16(p); p += 2; n -= 2; }
    if (n) sum += uint16_t(*p) << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return uint16_t(~sum);
}
// Only an outbound ACK for the exact tuple supplies the local receive sequence.
// Accept truncated payloads, but never truncated headers or IPv4 fragments.
inline std::optional<uint32_t> ack(const uint8_t* p, size_t n, int link, const Tuple& t) {
    size_t off = 0;
    if (link == DLT_EN10MB) {
        if (n < 14) return {};
        auto type = u16(p + 12); off = 14;
        for (int tags = 0; tags < 2 && (type == 0x8100 || type == 0x88a8); ++tags) {
            if (n < off + 4) return {};
            type = u16(p + off + 2); off += 4;
        }
        if (type != 0x0800) return {};
    } else if (link == DLT_NULL || link == DLT_LOOP) {
        if (n < 4) return {};
        uint32_t family; std::memcpy(&family, p, 4);
        if (link == DLT_LOOP) family = ntohl(family);
        if (family != AF_INET) return {};
        off = 4;
    } else if (link != DLT_RAW) return {};
    if (n < off + 20) return {};
    p += off; n -= off;
    const size_t ihl = (p[0] & 15) * 4;
    const size_t total = u16(p + 2);
    if ((p[0] >> 4) != 4 || ihl < 20 || n < ihl + 20 || total < ihl + 20 ||
        p[9] != IPPROTO_TCP || (u16(p + 6) & 0x3fff)) return {};
    if (std::memcmp(p + 12, &t.local, 4) || std::memcmp(p + 16, &t.remote, 4)) return {};
    const auto* tcp = p + ihl;
    const size_t thl = (tcp[12] >> 4) * 4;
    if (thl < 20 || n < ihl + thl || total < ihl + thl ||
        u16(tcp) != t.localPort || u16(tcp + 2) != t.remotePort ||
        !(tcp[13] & 0x10) || (tcp[13] & 0x07)) return {};
    return u32(tcp + 8);
}
// Wire-order packet; the Darwin raw-socket adapter changes ip_len to host order.
inline std::array<uint8_t, 40> reset(const Tuple& t, uint32_t sequence) {
    std::array<uint8_t, 40> p{};
    p[0] = 0x45; put16(p.data() + 2, 40); p[8] = 64; p[9] = IPPROTO_TCP;
    std::memcpy(p.data() + 12, &t.remote, 4);
    std::memcpy(p.data() + 16, &t.local, 4);
    put16(p.data() + 20, t.remotePort); put16(p.data() + 22, t.localPort);
    put32(p.data() + 24, sequence); p[32] = 0x50; p[33] = 0x04;
    std::array<uint8_t, 32> pseudo{};
    std::memcpy(pseudo.data(), p.data() + 12, 8);
    pseudo[9] = IPPROTO_TCP; put16(pseudo.data() + 10, 20);
    std::memcpy(pseudo.data() + 12, p.data() + 20, 20);
    put16(p.data() + 36, checksum(pseudo.data(), pseudo.size()));
    put16(p.data() + 10, checksum(p.data(), 20));
    return p;
}
}

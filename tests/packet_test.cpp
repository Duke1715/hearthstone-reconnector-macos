#include "../src/Packet.h"
#include <cassert>
#include <iostream>
#include <vector>

int main() {
    packet::Tuple t{htonl(0x0a000002), htonl(0xcb007109), 50123, 1119};
    auto rst = packet::reset(t, 0x12345678);
    assert(packet::checksum(rst.data(), 20) == 0);
    assert(rst[33] == 4 && packet::u32(rst.data() + 24) == 0x12345678);
    assert(packet::u16(rst.data() + 20) == 1119 && packet::u16(rst.data() + 22) == 50123);
    assert(std::memcmp(rst.data() + 16, &t.local, 4) == 0);
    std::array<uint8_t, 32> pseudo{};
    std::memcpy(pseudo.data(), rst.data() + 12, 8);
    pseudo[9] = 6; pseudo[11] = 20;
    std::memcpy(pseudo.data() + 12, rst.data() + 20, 20);
    assert(packet::checksum(pseudo.data(), pseudo.size()) == 0);
    // Independent outbound ACK fixture: IPv4 + TCP, not built by reset().
    std::array<uint8_t, 40> ack{0x45, 0, 0, 40, 0, 0, 0x40, 0, 64, 6};
    std::memcpy(ack.data() + 12, &t.local, 4); std::memcpy(ack.data() + 16, &t.remote, 4);
    packet::put16(ack.data() + 20, t.localPort); packet::put16(ack.data() + 22, t.remotePort);
    ack[32] = 0x50; ack[33] = 0x10; packet::put32(ack.data() + 28, 0xffffffff);
    assert(packet::ack(ack.data(), ack.size(), DLT_RAW, t) == 0xffffffff);
    for (size_t n = 0; n < ack.size(); ++n) assert(!packet::ack(ack.data(), n, DLT_RAW, t));
    auto bad = ack; bad[6] = 0x20; assert(!packet::ack(bad.data(), bad.size(), DLT_RAW, t));
    for (uint8_t flag : {1, 2, 4}) {
        bad = ack; bad[33] |= flag; assert(!packet::ack(bad.data(), bad.size(), DLT_RAW, t));
    }
    bad = ack; bad[20] ^= 1; assert(!packet::ack(bad.data(), bad.size(), DLT_RAW, t));
    bad = ack; bad[32] = 0xf0; assert(!packet::ack(bad.data(), bad.size(), DLT_RAW, t));
    assert(!packet::ack(rst.data(), rst.size(), DLT_RAW, t));
    std::vector<uint8_t> ethernet(14 + ack.size());
    ethernet[12] = 8; std::memcpy(ethernet.data() + 14, ack.data(), ack.size());
    assert(packet::ack(ethernet.data(), ethernet.size(), DLT_EN10MB, t) == 0xffffffff);
    std::vector<uint8_t> loop(4 + ack.size()); uint32_t family = AF_INET;
    std::memcpy(loop.data(), &family, 4); std::memcpy(loop.data() + 4, ack.data(), ack.size());
    assert(packet::ack(loop.data(), loop.size(), DLT_NULL, t) == 0xffffffff);
    std::cout << "PASS: ACK parsing, tuple/direction checks, truncation, fragments, RST and checksums\n";
}

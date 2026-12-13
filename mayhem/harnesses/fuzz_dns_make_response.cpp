// libFuzzer harness for multipass's embedded DNS responder: the bytes are one UDP datagram as
// dns::Server receives it from the host's resolver (src/network/dns_server.cpp hands each datagram to
// dns::make_response). Parses with c-ares, normalizes the name, matches the zone, looks hosts up and
// serializes the reply.
#include "src/network/dns_message.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace mpd = multipass::dns;
using boost::asio::ip::address_v4;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    static const mpd::DnsZone zone{"multipass", 300};
    // Fixed, read-only host table: one host with a single address, one with two, the rest unknown.
    static const mpd::HostLookup lookup = [](std::string_view host) -> std::vector<address_v4> {
        if (host == "primary")
            return {address_v4{{10, 0, 0, 2}}};
        if (host == "multi")
            return {address_v4{{10, 0, 0, 3}}, address_v4{{192, 168, 64, 7}}};
        return {};
    };

    const auto response = mpd::make_response(std::span<const uint8_t>{data, size}, zone, lookup);
    // A reply always echoes the 12-byte header with QR set.
    if (response && (response->size() < 12 || !((*response)[2] & 0x80)))
        __builtin_trap();
    (void)mpd::normalize_name(std::string_view{reinterpret_cast<const char*>(data), size});
    return 0;
}

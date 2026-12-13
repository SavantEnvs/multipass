// libFuzzer harness for multipass::IPAddress string parsing (src/network/ip_address.cpp), used on
// addresses read from the CLI, RPC requests and persisted network configuration.
#include <multipass/ip_address.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <stdexcept>
#include <string>

namespace mp = multipass;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::string text{reinterpret_cast<const char*>(data), size};
    try
    {
        const mp::IPAddress ip{text};
        // Formatting and re-parsing a parsed address must give the same address back.
        const mp::IPAddress again{ip.as_string()};
        if (again != ip || mp::IPAddress{ip.as_uint32()} != ip)
            std::abort();
        (void)(ip + 1);
    }
    catch (const std::invalid_argument&)
    {
    }
    return 0;
}

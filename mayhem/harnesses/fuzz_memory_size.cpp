// libFuzzer harness for multipass::MemorySize (src/utils/memory_size.cpp): parses the --memory/--disk
// values of `launch`, the `local.<instance>.memory|disk` settings and sizes stored in instance specs.
#include <multipass/exceptions/invalid_memory_size_exception.h>
#include <multipass/memory_size.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace mp = multipass;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    const std::string text{reinterpret_cast<const char*>(data), size};
    try
    {
        const mp::MemorySize m{text};
        (void)m.in_kilobytes();
        (void)m.in_megabytes();
        (void)m.in_gigabytes();
        for (unsigned precision : {0u, 1u, 3u})
            (void)m.human_readable(precision, precision == 1);
        (void)mp::MemorySize::from_bytes(m.in_bytes()).human_readable();
    }
    catch (const mp::InvalidMemorySizeException&)
    {
    }
    return 0;
}

// File-input target for multipass::XzImageDecoder (src/xz_decoder/xz_image_decoder.cpp) and the
// xz-embedded decoder under it. The daemon runs it on .xz images it downloads from image servers, and
// on local custom images (`launch file:///path/image.img.xz`, src/daemon/default_vm_image_vault.cpp),
// so its input is untrusted data.
//
// Usage: xz_decoder <file.xz>. decode_to() takes a file path, so Mayhem's input file (`@@`) is passed
// as is, the same way the vault passes the downloaded file. It is a file-input target rather than a
// libFuzzer one because decode_to() fails on an empty file (0/0 progress, cast to int: UBSan
// float-cast-overflow), and libFuzzer always runs the empty input first, so a libFuzzer target could
// never get past it. That is a real, reachable upstream bug, so it is not filtered out; the 0-byte
// seed mayhem/xz_decoder/testsuite/zero_length.xz reproduces it.
// The decoded image goes to /dev/null: what is fuzzed is the decoding, and a small input can
// legitimately decode to gigabytes that would otherwise fill the scratch disk.
#include <multipass/rpc/multipass.grpc.pb.h>
#include <multipass/xz_image_decoder.h>

#include <cstdio>
#include <stdexcept>

namespace mp = multipass;

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::fprintf(stderr, "usage: %s <file.xz>\n", argv[0]);
        return 2;
    }
    try
    {
        const mp::XzImageDecoder decoder;
        decoder.decode_to(argv[1], "/dev/null", [](int, int) { return true; });
    }
    catch (const std::runtime_error& e)
    {
        std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
    return 0;
}

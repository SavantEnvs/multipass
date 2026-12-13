// Known-answer tests for the code the fuzz targets reach: multipass::dns::make_response /
// normalize_name (src/network/dns_message.cpp), multipass::IPAddress (src/network/ip_address.cpp),
// the cloud-init YAML helpers (src/utils/yaml_node_utils.cpp), MemorySize (src/utils/memory_size.cpp) and
// XzImageDecoder (src/xz_decoder/xz_image_decoder.cpp). Mirrors cases from upstream's
// tests/unit/test_dns_server.cpp, test_ip_address.cpp, test_utils.cpp, test_memory_size.cpp and
// test_xz_image_decoder.cpp, which need the
// full vcpkg/Qt/gRPC test build. Prints one "PASS <name>" / "FAIL <name>" line per test.
#include "src/network/dns_message.h"
#include <multipass/exceptions/invalid_memory_size_exception.h>
#include <multipass/ip_address.h>
#include <multipass/memory_size.h>
#include <multipass/network_interface.h>
#include <multipass/rpc/multipass.grpc.pb.h>
#include <multipass/xz_image_decoder.h>
#include <multipass/yaml_node_utils.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace mpd = multipass::dns;
namespace mp = multipass;
using boost::asio::ip::address_v4;
using Bytes = std::vector<std::uint8_t>;

namespace
{
int passed = 0, failed = 0;

void check(const char* name, bool ok)
{
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    (ok ? passed : failed)++;
}

Bytes query(const std::string& name, std::uint16_t qtype, std::uint16_t flags = 0x0100,
            std::uint16_t qclass = 1)
{
    Bytes b{0x12, 0x34, std::uint8_t(flags >> 8), std::uint8_t(flags), 0, 1, 0, 0, 0, 0, 0, 0};
    std::size_t start = 0;
    while (start <= name.size())
    {
        auto dot = name.find('.', start);
        if (dot == std::string::npos)
            dot = name.size();
        if (dot > start)
        {
            b.push_back(std::uint8_t(dot - start));
            b.insert(b.end(), name.begin() + start, name.begin() + dot);
        }
        start = dot + 1;
    }
    b.push_back(0);
    b.insert(b.end(), {std::uint8_t(qtype >> 8), std::uint8_t(qtype), std::uint8_t(qclass >> 8),
                       std::uint8_t(qclass)});
    return b;
}

std::uint16_t u16(const Bytes& b, std::size_t i) { return std::uint16_t(b[i] << 8 | b[i + 1]); }

bool ends_with(const Bytes& b, const Bytes& tail)
{
    return b.size() >= tail.size() && std::equal(tail.begin(), tail.end(), b.end() - tail.size());
}
} // namespace

int main()
{
    const mpd::DnsZone zone{"multipass", 300};
    const mpd::HostLookup lookup = [](std::string_view host) -> std::vector<address_v4> {
        if (host == "primary")
            return {address_v4{{10, 0, 0, 2}}};
        if (host == "multi")
            return {address_v4{{10, 0, 0, 3}}, address_v4{{192, 168, 64, 7}}};
        return {};
    };

    check("normalize_name_lowercases_and_strips_dots",
          mpd::normalize_name("..Primary.MultiPass..") == "primary.multipass");

    {
        auto r = mpd::make_response(query("primary.multipass", 1), zone, lookup);
        check("a_query_known_host_answers", r && r->size() > 12 && u16(*r, 0) == 0x1234 &&
                                                u16(*r, 2) == 0x8500 && u16(*r, 4) == 1 &&
                                                u16(*r, 6) == 1 && u16(*r, 8) == 0 &&
                                                ends_with(*r, {0, 0, 0x01, 0x2c, 0, 4, 10, 0, 0, 2}));
    }
    {
        auto r = mpd::make_response(query("MULTI.multipass", 1, 0x0000), zone, lookup);
        check("a_query_two_addresses_no_rd", r && u16(*r, 2) == 0x8400 && u16(*r, 6) == 2 &&
                                                 ends_with(*r, {0, 4, 192, 168, 64, 7}));
    }
    {
        auto r = mpd::make_response(query("nope.multipass", 1), zone, lookup);
        check("unknown_host_is_nxdomain_with_soa",
              r && (u16(*r, 2) & 0xf) == 3 && u16(*r, 6) == 0 && u16(*r, 8) == 1);
    }
    {
        auto r = mpd::make_response(query("multipass", 1), zone, lookup);
        check("apex_is_noerror_without_answers",
              r && (u16(*r, 2) & 0xf) == 0 && u16(*r, 6) == 0 && u16(*r, 8) == 1);
    }
    {
        auto r = mpd::make_response(query("primary.multipass", 28), zone, lookup);
        check("aaaa_for_known_host_has_no_answer", r && (u16(*r, 2) & 0xf) == 0 && u16(*r, 6) == 0);
    }
    {
        auto r = mpd::make_response(query("a.primary.multipass", 1), zone, lookup);
        check("nested_name_is_nxdomain", r && (u16(*r, 2) & 0xf) == 3);
    }
    check("other_zone_dropped", !mpd::make_response(query("example.com", 1), zone, lookup));
    check("response_dropped", !mpd::make_response(query("primary.multipass", 1, 0x8100), zone, lookup));
    check("chaos_class_dropped", !mpd::make_response(query("primary.multipass", 1, 0x0100, 3), zone, lookup));
    {
        Bytes truncated = query("primary.multipass", 1);
        truncated.resize(15);
        check("truncated_dropped", !mpd::make_response(truncated, zone, lookup));
    }

    check("ip_parse_to_uint32", mp::IPAddress{"192.168.1.10"}.as_uint32() == 0xC0A8010Au);
    check("ip_from_uint32_to_string", mp::IPAddress{0x0A000001u}.as_string() == "10.0.0.1");
    check("ip_add_carries", (mp::IPAddress{"10.0.0.255"} + 1).as_string() == "10.0.1.0");
    check("ip_ordering", mp::IPAddress{"10.0.0.2"} < mp::IPAddress{"10.0.1.1"});
    for (const char* bad : {"256.0.0.1", "1.2.3", "a.b.c.d", "-1.0.0.0", ""})
    {
        bool threw = false;
        try
        {
            mp::IPAddress{std::string{bad}};
        }
        catch (const std::invalid_argument&)
        {
            threw = true;
        }
        check((std::string{"ip_rejects:"} + bad).c_str(), threw);
    }

    namespace mpu = multipass::utils;
    {
        auto meta = mpu::make_cloud_init_meta_config("vm2", "local-hostname: vm1\ninstance-id: vm1_e\n");
        check("meta_config_renames_host_and_id",
              meta["instance-id"].as<std::string>() == "vm2_e" &&
                  meta["local-hostname"].as<std::string>() == "vm2" &&
                  meta["cloud-name"].as<std::string>() == "multipass");
    }
    {
        auto meta = mpu::make_cloud_init_meta_config_with_id_tweak("instance-id: vm1\n");
        check("meta_id_tweak_appends_e", meta["instance-id"].as<std::string>() == "vm1_e");
    }
    {
        auto net = mpu::make_cloud_init_network_config(
            "52:54:00:aa:bb:cc", {{"x", "52:54:00:dd:ee:ff", true}, {"y", "52:54:00:00:00:01", false}});
        check("network_config_default_and_extra",
              net["version"].as<std::string>() == "2" &&
                  net["ethernets"]["eth0"]["match"]["macaddress"].as<std::string>() == "52:54:00:aa:bb:cc" &&
                  net["ethernets"]["eth1"]["dhcp4-overrides"]["route-metric"].as<int>() == 200 &&
                  net["ethernets"]["eth1"]["optional"].as<bool>() && !net["ethernets"]["eth2"]);
    }
    {
        auto base = mpu::emit_cloud_config(mpu::make_cloud_init_network_config("52:54:00:aa:bb:cc", {}));
        auto net = mpu::add_extra_interface_to_network_config("52:54:00:aa:bb:cc",
                                                              {"x", "52:54:00:dd:ee:ff", true},
                                                              base.substr(base.find('\n') + 1));
        check("add_extra_interface_picks_eth1",
              net["ethernets"]["eth1"]["match"]["macaddress"].as<std::string>() == "52:54:00:dd:ee:ff" &&
                  net["ethernets"]["eth1"]["set-name"].as<std::string>() == "eth1");
    }
    {
        YAML::Node n;
        n["mode"] = "0755";
        n["url"] = "http://x";
        check("emit_cloud_config_quotes_octal_and_colon",
              mpu::emit_cloud_config(n) == "#cloud-config\nmode: \"0755\"\nurl: \"http://x\"\n");
    }
    check("memory_1G", mp::MemorySize{"1G"}.in_bytes() == 1073741824LL);
    check("memory_decimal_mib", mp::MemorySize{"1.5MiB"}.in_bytes() == 1572864LL);
    check("memory_plain_bytes", mp::MemorySize{" 1024 "}.in_kilobytes() == 1);
    check("memory_human_readable", mp::MemorySize{"3G"}.human_readable() == "3.0GiB" &&
                                       mp::MemorySize{"1536K"}.human_readable(2, true) == "1.5MiB");
    for (const char* bad : {"1.5", "12X", "G", "-1M"})
    {
        bool threw = false;
        try
        {
            mp::MemorySize{std::string{bad}};
        }
        catch (const mp::InvalidMemorySizeException&)
        {
            threw = true;
        }
        check((std::string{"memory_rejects:"} + bad).c_str(), threw);
    }

    {
        // upstream test_xz_image_decoder.cpp's sample: `echo "Hello from unit test" | xz` (CRC64 check).
        const unsigned char sample[] = {
            0xfd, 0x37, 0x7a, 0x58, 0x5a, 0x00, 0x00, 0x04, 0xe6, 0xd6, 0xb4, 0x46, 0x04, 0xc0, 0x19,
            0x15, 0x21, 0x01, 0x16, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x09, 0xe3,
            0x90, 0xb5, 0x01, 0x00, 0x14, 0x48, 0x65, 0x6c, 0x6c, 0x6f, 0x20, 0x66, 0x72, 0x6f, 0x6d,
            0x20, 0x75, 0x6e, 0x69, 0x74, 0x20, 0x74, 0x65, 0x73, 0x74, 0x0a, 0x00, 0x00, 0x00, 0x00,
            0x76, 0xc1, 0x18, 0xdc, 0xce, 0x6d, 0x48, 0x0c, 0x00, 0x01, 0x35, 0x15, 0x76, 0x93, 0x6a,
            0xef, 0x1f, 0xb6, 0xf3, 0x7d, 0x01, 0x00, 0x00, 0x00, 0x00, 0x04, 0x59, 0x5a};
        const char* tmpdir = std::getenv("TMPDIR");
        std::string dir = std::string{tmpdir && *tmpdir ? tmpdir : "/tmp"} + "/xz_ka_XXXXXX";
        if (!mkdtemp(dir.data()))
            throw std::runtime_error{"mkdtemp failed"};
        const std::filesystem::path xz = std::filesystem::path{dir} / "sample.xz",
                                    bad = std::filesystem::path{dir} / "bad.xz",
                                    out = std::filesystem::path{dir} / "out.img";
        std::ofstream{xz, std::ios::binary}.write(reinterpret_cast<const char*>(sample), sizeof sample);
        std::ofstream{bad, std::ios::binary} << "This is not an xz file";
        auto slurp = [](const std::filesystem::path& p) {
            std::ifstream f{p, std::ios::binary};
            return std::string{std::istreambuf_iterator<char>{f}, {}};
        };
        auto error_of = [&](const std::filesystem::path& in, const std::filesystem::path& to) {
            try
            {
                mp::XzImageDecoder{}.decode_to(in, to, [](int, int) { return true; });
            }
            catch (const std::runtime_error& e)
            {
                return std::string{e.what()};
            }
            return std::string{};
        };

        std::vector<std::pair<int, int>> progress;
        mp::XzImageDecoder{}.decode_to(xz, out, [&](int type, int pct) {
            progress.emplace_back(type, pct);
            return true;
        });
        check("xz_decodes_sample", slurp(out) == "Hello from unit test\n");
        check("xz_reports_extract_progress",
              !progress.empty() && progress.back() == std::pair{int(mp::LaunchProgress::EXTRACT), 100});
        check("xz_rejects_non_xz", error_of(bad, out) == "not a xz file");
        check("xz_missing_input_fails_to_open",
              error_of(std::filesystem::path{dir} / "nope.xz", out).starts_with("failed to open"));
        std::string corrupt{reinterpret_cast<const char*>(sample), sizeof sample};
        corrupt[40] ^= 0x01; // a payload byte: the CRC64 check must catch it
        std::ofstream{bad, std::ios::binary | std::ios::trunc} << corrupt;
        check("xz_detects_corrupt_payload", error_of(bad, out) == "xz file is corrupt");
        std::filesystem::remove_all(dir);
    }

    std::printf("RESULT passed=%d failed=%d\n", passed, failed);
    return failed ? 1 : 0;
}

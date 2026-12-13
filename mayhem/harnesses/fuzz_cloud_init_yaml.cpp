// libFuzzer harness for multipass's cloud-init YAML handling (src/utils/yaml_node_utils.cpp). The
// daemon runs these on meta-data / network-config read back from an instance's cloud-init ISO
// (CloudInitIso::update_* in src/iso/cloud_init_iso.cpp) when cloning, renaming or adding interfaces,
// and emits user cloud-config. The first byte picks the entry point, the rest is the file content.
#include <multipass/network_interface.h>
#include <multipass/yaml_node_utils.h>

#include <yaml-cpp/yaml.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace mp = multipass;
namespace mpu = multipass::utils;

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    if (size < 1)
        return -1;
    const unsigned selector = data[0];
    const std::string content{reinterpret_cast<const char*>(data + 1), size - 1};
    const std::string mac = "52:54:00:aa:bb:cc";
    const mp::NetworkInterface extra{"eth-extra", "52:54:00:dd:ee:ff", (selector & 0x10) != 0};

    try
    {
        YAML::Node node;
        switch (selector % 5)
        {
        case 0:
            node = mpu::make_cloud_init_meta_config("fuzz-vm", content);
            break;
        case 1:
            node = mpu::make_cloud_init_meta_config_with_id_tweak(content,
                                                                  selector & 0x20 ? "new-id" : "");
            break;
        case 2:
            node = mpu::make_cloud_init_network_config(mac, {extra, {"x", "52:54:00:01:02:03", true}},
                                                       content);
            break;
        case 3:
            node = mpu::add_extra_interface_to_network_config(mac, extra, content);
            break;
        default:
            node = YAML::Load(content);
            break;
        }
        (void)mpu::emit_cloud_config(node);
    }
    catch (const YAML::Exception&)
    {
        // Malformed YAML or a field of the wrong type: the daemon reports it as an error.
    }
    catch (const std::runtime_error&)
    {
        // emit_yaml: "Failed to emit YAML".
    }
    return 0;
}

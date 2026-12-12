#include "plugin/plugin_abi.hpp"
#include <iostream>

class IdentityElement : public solis::Element {
 public:
    explicit IdentityElement(std::string name) : Element(std::move(name)) {
        auto src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(src);

        auto sink = std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this, src](const solis::PacketPtr& pkt) {
                std::cout << "[" << _name << "] Forwarded type=" << pkt->type().name << " size=" << pkt->size_bytes()
                          << "B\n";
                src->push(pkt);
            });
        add_sink_pad(sink);
    }
};

SOLIS_DEFINE_PLUGIN(IdentityElement, "identity", "0.0.1", "Pass-through element for debugging and latency inspection",
                    "SOLIS Team")

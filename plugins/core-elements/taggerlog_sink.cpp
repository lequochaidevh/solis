#include "plugin/plugin_abi.hpp"
#include <iostream>

class TaggerLogSink : public solis::Element {
 public:
    explicit TaggerLogSink(std::string name) : Element(std::move(name)) {
        add_sink_pad(std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this](const solis::PacketPtr& pkt) {
                std::cout << "[" << _name << "] (" << pkt->type.name << ", " << pkt->size_bytes << "B) ";

                if (pkt->type.name == "text/plain") {
                    for (const auto& slice : pkt->slices) {
                        std::cout.write(reinterpret_cast<const char*>(slice.ptr), slice.size);
                    }
                } else {
                    std::cout << "<binary " << pkt->slices.size() << " slice(s)>";
                }
                std::cout << "\n";
            }));
    }
};

SOLIS_DEFINE_PLUGIN(TaggerLogSink, "taggerlogsink", "0.0.1", "Prints incoming packets to stdout", "SOLIS Team")

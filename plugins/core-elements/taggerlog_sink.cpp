#include "plugin/plugin_abi.hpp"
#include <iostream>

class TaggerLogSink : public solis::Element {
 public:
    explicit TaggerLogSink(std::string name) : Element(std::move(name)) {
        add_sink_pad(std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this](const solis::PacketPtr& pkt) {
                std::cout << "[" << _name << "] (" << pkt->type.name << ", " << pkt->size_bytes << "B) ";

                // Outer-to-inner prefix: tagger2 -> tagger1
                auto prefixes = pkt->get_all_meta<std::string>("prefix");
                for (auto it = prefixes.rbegin(); it != prefixes.rend(); ++it) {
                    std::cout << **it;
                }

                if (pkt->type.name == "text/plain") {
                    if (auto text = pkt->get<std::string>()) std::cout << *text;
                } else {
                    std::cout << "<binary " << pkt->size_bytes << "B>";
                }

                // Inner-to-outer suffix: tagger1 -> tagger2
                for (const auto& suf : pkt->get_all_meta<std::string>("suffix")) {
                    std::cout << *suf;
                }
                std::cout << "\n";
            }));
    }
};

SOLIS_DEFINE_PLUGIN(TaggerLogSink, "taggerlogsink", "0.0.1", "Prints incoming packets to stdout", "SOLIS Team")

#include "plugin/plugin_abi.hpp"
#include <iostream>

class TextAffixSink : public solis::Element {
 public:
    explicit TextAffixSink(std::string name) : Element(std::move(name)) {
        add_sink_pad(std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this](const solis::PacketPtr& pkt) {
                std::cout << "[" << _name << "] (" << pkt->type().name << ", " << pkt->size_bytes() << "B) ";

                // Outer-to-inner prefix: textaffix2 -> textaffix1
                auto prefixes = pkt->get_all_meta<std::string>("prefix");
                for (auto it = prefixes.rbegin(); it != prefixes.rend(); ++it) {
                    std::cout << **it;
                }

                if (pkt->type().name == "text/plain") {
                    if (auto text = pkt->get<std::string>()) std::cout << *text;
                } else {
                    std::cout << "<binary " << pkt->size_bytes() << "B>";
                }

                // Inner-to-outer suffix: textaffix1 -> textaffix2
                for (const auto& suf : pkt->get_all_meta<std::string>("suffix")) {
                    std::cout << *suf;
                }
                std::cout << "\n";
            }));
    }
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(TextAffixSink, "textaffixsink", SOLIS_PLUGIN_API_VERSION_STR,
                               "Prints incoming packets with accumulated affix metadata to stdout", "SOLIS Core Team",
                               SOLIS_PROPERTY("show_timestamp", "bool", "false",
                                              "Include nanosecond packet timestamp in console output"),
                               SOLIS_PROPERTY("show_type", "bool", "true",
                                              "Include packet type descriptor name in console output"))

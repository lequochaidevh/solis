#include "plugin/plugin_abi.hpp"
#include <iostream>

class ConsoleSink : public solis::Element {
 public:
    explicit ConsoleSink(std::string name) : Element(std::move(name)) {
        add_sink_pad(std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                      [this](const solis::PacketPtr& pkt) {
                                                          std::cout << "[" << _name << "] (" << pkt->type.name << ") ";
                                                          if (pkt->type.name == "text/plain") {
                                                              std::cout << *pkt->get<std::string>();
                                                          } else {
                                                              std::cout << "<binary " << pkt->size_bytes << " bytes>";
                                                          }
                                                          std::cout << "\n";
                                                      }));
    }
};

SOLIS_DEFINE_PLUGIN(ConsoleSink, "console-sink", "0.0.1", "Prints incoming packets to stdout", "SOLIS Team")

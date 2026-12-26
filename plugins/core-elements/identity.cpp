#include "plugin/plugin_abi.hpp"

class Identity : public solis::Element {
 public:
    explicit Identity(std::string name) : Element(std::move(name)) {
        auto src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(src);

        auto sink = std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this, src](const solis::PacketPtr& pkt) {
                if (!_silent) {
                    post_message(solis::MessageType::INFO, "[" + _name + "] Forwarded type=" + pkt->type().name +
                                                               " size=" + std::to_string(pkt->size_bytes()) + "B\n");
                }
                src->push(pkt);
            });
        add_sink_pad(sink);
    }

 protected:
    solis::PropertyError on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "silent") {
            _silent = (value == "true" || value == "1");
            return solis::PropertyError::Success;
        }
        return solis::PropertyError::UnkownKey;
    }

 private:
    bool _silent{true};
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(Identity, "identity", SOLIS_PLUGIN_API_VERSION_STR,
                               "Pass-through element for debugging and latency inspection", "SOLIS Core Team",
                               SOLIS_PROPERTY("silent", "bool", "true",
                                              "Disable per-packet debug logging on pass-through"))

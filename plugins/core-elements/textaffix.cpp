#include "plugin/plugin_abi.hpp"
#include <string>

class TextAffix : public solis::Element {
 public:
    explicit TextAffix(std::string name) : Element(std::move(name)) {
        auto src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(src);

        // Default properties
        set_property("prefix", "");
        set_property("suffix", " [TAGGED]");

        auto sink = std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this, src](const solis::PacketPtr& pkt) {
                // 1. Shallow clone the Packet wrapper (0 bytes of original payload copied)
                auto out_pkt = pkt->shallow_clone();

                // 2. Attach prefix metadata if configured
                if (!_prefix.empty()) {
                    out_pkt->append_meta<std::string>(std::make_shared<std::string>(_prefix), "prefix");
                }

                // 3. Attach suffix metadata if configured
                if (!_suffix.empty()) {
                    out_pkt->append_meta<std::string>(std::make_shared<std::string>(_suffix), "suffix");
                }

                src->push(out_pkt);
            });
        add_sink_pad(sink);
    }

 protected:
    solis::PropertyError on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "prefix") {
            _prefix = value;
            return solis::PropertyError::Success;
        } else if (key == "suffix") {
            _suffix = value;
            return solis::PropertyError::Success;
        }
        return solis::PropertyError::UnkownKey;
    }

 private:
    std::string _prefix;
    std::string _suffix{" [TAGGED]"};
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(TextAffix, "textaffix", SOLIS_PLUGIN_API_VERSION_STR,
                               "Attaches zero-copy prefix and suffix metadata to packets", "SOLIS Core Team",
                               SOLIS_PROPERTY("prefix", "string", "\"\"", "Prefix string attached to packet metadata"),
                               SOLIS_PROPERTY("suffix", "string", "\"\"", "Suffix string attached to packet metadata"))

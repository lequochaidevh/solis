#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

class TextAffix : public solis::Element {
 public:
    explicit TextAffix(std::string name) : Element(std::move(name)) {
        auto src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(src);

        auto sink = std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this, src](const solis::PacketPtr& pkt) {
                if (!pkt) {
                    return;
                }

                // Zero-copy passthrough when neither prefix nor suffix is configured
                if (_prefix.empty() && _suffix.empty()) {
                    src->push(pkt);
                    return;
                }

                auto out_pkt = pkt;

                // 1. Handle explicit "text/plain" std::string payloads (e.g., timersrc, sharedfdconv)
                if (out_pkt->type().name == "text/plain") {
                    if (auto str = solis::Packet::make_writable<std::string>(out_pkt)) {
                        if (!_prefix.empty()) {
                            str->insert(0, _prefix);
                        }
                        if (!_suffix.empty()) {
                            str->append(_suffix);
                        }
                        src->push(out_pkt);
                        return;
                    }
                }

                // 2. Handle solis::DynamicBytes payloads (e.g., serialsrc, udpsrc)
                if (auto dyn = solis::Packet::make_writable<solis::DynamicBytes>(out_pkt)) {
                    if (!_prefix.empty()) {
                        dyn->data.insert(dyn->data.begin(), reinterpret_cast<const uint8_t*>(_prefix.data()),
                                         reinterpret_cast<const uint8_t*>(_prefix.data() + _prefix.size()));
                    }
                    if (!_suffix.empty()) {
                        dyn->data.insert(dyn->data.end(), reinterpret_cast<const uint8_t*>(_suffix.data()),
                                         reinterpret_cast<const uint8_t*>(_suffix.data() + _suffix.size()));
                    }
                    src->push(out_pkt);
                    return;
                }

                // 3. Do not corrupt unsupported binary struct payloads; warn and forward untouched
                post_message(solis::MessageType::WARNING, "Unsupported payload type '" + out_pkt->type().name +
                                                              "' for textaffix; forwarding unchanged");
                src->push(pkt);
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
                               "Prepends prefix and appends suffix to text/plain or DynamicBytes payloads",
                               "SOLIS Core Team",
                               SOLIS_PROPERTY("prefix", "string", "", "Prefix string prepended to payload"),
                               SOLIS_PROPERTY("suffix", "string", " [TAGGED]", "Suffix string appended to payload"))

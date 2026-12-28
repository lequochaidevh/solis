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

                // Shallow-clone Packet shell (0 bytes of original payload copied)
                auto out_pkt = pkt->shallow_clone();

                // Bridge legacy single-object packets into slice chain without copying payload
                if (!out_pkt->has_slices()) {
                    if (out_pkt->type().name == "text/plain") {
                        if (auto str = out_pkt->get<std::string>()) {
                            out_pkt->append_slice(
                                solis::BufferSlice{str, reinterpret_cast<const uint8_t*>(str->data()), str->size()});
                        }
                    } else if (auto dyn = out_pkt->get<solis::DynamicBytes>()) {
                        out_pkt->append_slice(solis::BufferSlice{dyn, dyn->bytes(), dyn->size()});
                    } else {
                        post_message(solis::MessageType::WARNING, "Unsupported payload type '" + pkt->type().name +
                                                                      "' for textaffix; forwarding unchanged");
                        src->push(pkt);
                        return;
                    }
                }

                // Zero-copy scatter-gather prepend & append
                if (!_prefix.empty()) {
                    out_pkt->prepend_slice(solis::BufferSlice::from_string(_prefix));
                }
                if (!_suffix.empty()) {
                    out_pkt->append_slice(solis::BufferSlice::from_string(_suffix));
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
                               "Zero-copy scatter-gather prefix/suffix attachment for packet slices", "SOLIS Core Team",
                               SOLIS_PROPERTY("prefix", "string", "", "Prefix string prepended as zero-copy slice"),
                               SOLIS_PROPERTY("suffix", "string", " [TAGGED]",
                                              "Suffix string appended as zero-copy slice"))

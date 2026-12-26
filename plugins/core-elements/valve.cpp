#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

#include <atomic>
#include <memory>
#include <string>

namespace solis {

class Valve : public Element {
 public:
    explicit Valve(std::string name) : Element(std::move(name)), _drop(false) {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                               [this](const PacketPtr& pkt) { on_packet(pkt); }));

        set_property("drop", "false");
    }

 protected:
    solis::PropertyError on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "drop") {
            const bool next = (value == "true" || value == "1");
            _drop.store(next, std::memory_order_release);
            return solis::PropertyError::Success;
        }
        return solis::PropertyError::UnkownKey;
    }

 private:
    void on_packet(const PacketPtr& pkt) {
        if (!pkt || _drop.load(std::memory_order_acquire)) {
            return;
        }
        if (_src_pad) {
            _src_pad->push(pkt);
        }
    }

    std::shared_ptr<SrcPad> _src_pad;
    std::atomic<bool>       _drop;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(Valve, "valve", SOLIS_PLUGIN_API_VERSION_STR,
                               "Runtime gate element that passes or drops packets dynamically", "SOLIS Core Team",
                               SOLIS_PROPERTY("drop", "bool", "false",
                                              "Drop incoming packets when true, pass through when false"))

}  // namespace solis

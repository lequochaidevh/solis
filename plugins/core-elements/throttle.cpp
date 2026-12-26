#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>

namespace solis {

class Throttle : public Element {
 public:
    explicit Throttle(std::string name) : Element(std::move(name)), _min_interval_ns(100000000ULL) {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                               [this](const PacketPtr& pkt) { on_packet(pkt); }));

        set_property("max-fps", "10");
        set_property("min-interval-ms", "0");
    }

 protected:
    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "max-fps" || key == "max_fps") {
            try {
                double fps = std::stod(value);
                if (fps > 0.0) {
                    _min_interval_ns.store(static_cast<uint64_t>(1e9 / fps), std::memory_order_release);
                }
            } catch (...) {
            }
        } else if (key == "min-interval-ms" || key == "min_interval_ms") {
            try {
                double ms = std::stod(value);
                if (ms > 0.0) {
                    _min_interval_ns.store(static_cast<uint64_t>(ms * 1e6), std::memory_order_release);
                }
            } catch (...) {
            }
        }
    }

    bool on_state_change(State old_s, State new_s) override {
        (void)old_s;
        if (new_s == State::SOLIS_READY) {
            _last_emit_ns.store(0, std::memory_order_release);
        }
        return true;
    }

 private:
    static uint64_t now_ns() {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }

    void on_packet(const PacketPtr& pkt) {
        if (!pkt || !_src_pad) return;

        const uint64_t interval = _min_interval_ns.load(std::memory_order_acquire);
        if (interval == 0) {
            _src_pad->push(pkt);
            return;
        }

        const uint64_t now  = now_ns();
        uint64_t       last = _last_emit_ns.load(std::memory_order_acquire);

        while (true) {
            if (last != 0 && (now - last) < interval) {
                return;  // Drop packet exceeding target rate
            }
            if (_last_emit_ns.compare_exchange_weak(last, now, std::memory_order_acq_rel, std::memory_order_acquire)) {
                break;
            }
        }

        _src_pad->push(pkt);
    }

    std::shared_ptr<SrcPad> _src_pad;
    std::atomic<uint64_t>   _min_interval_ns;
    std::atomic<uint64_t>   _last_emit_ns{0};
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(Throttle, "throttle", SOLIS_PLUGIN_API_VERSION_STR,
                               "Lock-free rate limiter that caps downstream packet rate by max-fps or min-interval-ms",
                               "SOLIS Core Team",
                               SOLIS_PROPERTY("max-fps", "float", "10", "Maximum allowed packets per second"),
                               SOLIS_PROPERTY("min-interval-ms", "float", "0",
                                              "Alternative minimum interval between packets in ms"))

}  // namespace solis

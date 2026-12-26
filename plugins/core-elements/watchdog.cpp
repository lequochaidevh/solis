#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace solis {

class Watchdog : public Element {
 public:
    explicit Watchdog(std::string name)
        : Element(std::move(name)), _timeout_ms(1000), _fatal(false), _timed_out(false), _running(false) {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                               [this](const PacketPtr& pkt) { on_packet(pkt); }));

        set_property("timeout-ms", "1000");
        set_property("fatal", "false");
    }

    ~Watchdog() override { stop_monitor(); }

 protected:
    solis::PropertyError on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "timeout-ms") {
            try {
                int ms = std::stoi(value);
                if (ms > 0) {
                    _timeout_ms = ms;
                    return solis::PropertyError::Success;
                }
            } catch (...) {
            }
        } else if (key == "fatal") {
            _fatal = (value == "true" || value == "1");
            return solis::PropertyError::Success;
        }
        return solis::PropertyError::UnkownKey;
    }

    bool on_state_change(State old_s, State new_s) override {
        (void)old_s;
        if (new_s == State::SOLIS_PLAYING && !_running.load(std::memory_order_acquire)) {
            _last_seen_ns.store(now_ns(), std::memory_order_release);
            _timed_out.store(false, std::memory_order_release);
            {
                std::lock_guard<std::mutex> lock(_mtx);
                _running.store(true, std::memory_order_release);
            }
            _monitor = std::thread(&Watchdog::monitor_loop, this);
        } else if (new_s < State::SOLIS_PLAYING && _running.load(std::memory_order_acquire)) {
            stop_monitor();
        }
        return true;
    }

 private:
    static uint64_t now_ns() {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }

    void stop_monitor() {
        {
            std::lock_guard<std::mutex> lock(_mtx);
            if (!_running.exchange(false, std::memory_order_acq_rel)) return;
        }
        _cv.notify_all();
        if (_monitor.joinable()) {
            _monitor.join();
        }
    }

    void on_packet(const PacketPtr& pkt) {
        if (!pkt) return;

        _last_seen_ns.store(now_ns(), std::memory_order_release);
        if (_timed_out.exchange(false, std::memory_order_acq_rel)) {
            post_message(MessageType::INFO, "watchdog: stream recovered");
        }

        if (_src_pad) {
            _src_pad->push(pkt);
        }
    }

    void monitor_loop() {
        while (_running.load(std::memory_order_acquire)) {
            std::unique_lock<std::mutex> lock(_mtx);
            _cv.wait_for(lock, std::chrono::milliseconds(_timeout_ms),
                         [this]() { return !_running.load(std::memory_order_acquire); });

            if (!_running.load(std::memory_order_acquire)) break;

            const uint64_t elapsed_ms = (now_ns() - _last_seen_ns.load(std::memory_order_acquire)) / 1000000ULL;
            if (elapsed_ms >= static_cast<uint64_t>(_timeout_ms) &&
                !_timed_out.exchange(true, std::memory_order_acq_rel)) {
                const MessageType msg_type = _fatal ? MessageType::ERROR : MessageType::WARNING;
                post_message(msg_type, "watchdog: stream stalled for " + std::to_string(elapsed_ms) + " ms");
            }
        }
    }

    std::shared_ptr<SrcPad> _src_pad;
    int                     _timeout_ms;
    bool                    _fatal;
    std::atomic<uint64_t>   _last_seen_ns{0};
    std::atomic<bool>       _timed_out;
    std::atomic<bool>       _running;
    std::mutex              _mtx;
    std::condition_variable _cv;
    std::thread             _monitor;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(Watchdog, "watchdog", SOLIS_PLUGIN_API_VERSION_STR,
                               "Monitors packet flow and posts Bus alerts on stream timeout", "SOLIS Core Team",
                               SOLIS_PROPERTY("timeout-ms", "int", "1000", "Silence timeout in milliseconds"),
                               SOLIS_PROPERTY("fatal", "bool", "false",
                                              "Emit ERROR instead of WARNING when timeout triggers"))

}  // namespace solis

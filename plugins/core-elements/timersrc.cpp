#include "plugin/plugin_abi.hpp"
#include <atomic>
#include <thread>
#include <chrono>

class TimerSrc : public solis::Element {
 public:
    explicit TimerSrc(std::string name) : Element(std::move(name)) {
        add_src_pad(std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("text/plain"), this));
        (void*)set_property("interval-ms", "500");
        (void*)set_property("message", "ping");
    }

    ~TimerSrc() override { (void*)set_state(solis::State::SOLIS_NULL); }

 protected:
    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "interval-ms") {
            uint64_t ms = 0;
            if (const auto res = solis::parse_int(value, ms); is_err(res)) {
                return res;  // Returns Result::InvalidValue (1002) cleanly without crashing!
            }
            _interval_ms = ms;
            return solis::Result::Ok;
        } else if (key == "message") {
            _message = value;
            return solis::Result::Ok;
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if (new_s == solis::State::SOLIS_PLAYING && !_running) {
            _running = true;
            _worker  = std::thread([this]() {
                uint64_t seq = 0;
                while (_running) {
                    auto payload = std::make_shared<std::string>(_message + " #" + std::to_string(seq++));
                    auto pkt     = solis::Packet::make(payload, "text/plain");
                    get_src_pad("src")->push(pkt);
                    std::this_thread::sleep_for(std::chrono::milliseconds(_interval_ms));
                }
            });
        } else if (new_s < solis::State::SOLIS_PLAYING && _running) {
            _running = false;
            if (_worker.joinable()) _worker.join();
        }
        return solis::Result::Ok;
    }

 private:
    int               _interval_ms{500};
    std::string       _message{"ping"};
    std::atomic<bool> _running{false};
    std::thread       _worker;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    TimerSrc, "timersrc", SOLIS_PLUGIN_API_VERSION_STR, "Periodic text packet generator", "SOLIS Core Team",
    SOLIS_PROPERTY("interval-ms", "uint64", "1000", "Interval between generated packets in milliseconds"),
    SOLIS_PROPERTY("message", "string", "\"ping\"", "Base text payload emitted on each timer tick"))

#include "element.hpp"
#include "pad.hpp"
#include "plugin/plugin_abi.hpp"

#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

class Queue : public solis::Element {
 public:
    enum class LeakyMode {
        NONE,       // Block upstream producer until space is available
        UPSTREAM,   // Drop incoming (newest) packet when full
        DOWNSTREAM  // Drop oldest queued packet to make room for incoming packet
    };

    explicit Queue(std::string name) : Element(std::move(name)) {
        auto src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(src);

        auto sink = std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                     [this](const solis::PacketPtr& pkt) { enqueue_packet(pkt); });
        add_sink_pad(sink);
    }

    ~Queue() override { set_state(solis::State::SOLIS_NULL); }

 protected:
    solis::PropertyError on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "max-size") {
            try {
                size_t parsed = static_cast<size_t>(std::stoull(value));
                {
                    std::lock_guard<std::mutex> lock(_mtx);
                    _max_size = parsed;
                }
                _cv_not_full.notify_all();
                return solis::PropertyError::Success;
            } catch (const std::exception&) {
                post_message(solis::MessageType::ERROR, "Invalid max-size value: " + value);
                return solis::PropertyError::InvalidValue;
            }
        } else if (key == "leaky") {
            LeakyMode mode;
            if (value == "none" || value == "0") {
                mode = LeakyMode::NONE;
            } else if (value == "upstream" || value == "1") {
                mode = LeakyMode::UPSTREAM;
            } else if (value == "downstream" || value == "2") {
                mode = LeakyMode::DOWNSTREAM;
            } else {
                post_message(solis::MessageType::ERROR,
                             "Invalid leaky mode '" + value + "' (expected: none, upstream, downstream)");
                return solis::PropertyError::InvalidValue;
            }

            {
                std::lock_guard<std::mutex> lock(_mtx);
                _leaky = mode;
            }
            _cv_not_full.notify_all();
            return solis::PropertyError::Success;
        }
        return solis::PropertyError::UnkownKey;
    }

    bool on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if (new_s == solis::State::SOLIS_PLAYING && !_running) {
            {
                std::lock_guard<std::mutex> lock(_mtx);
                _running = true;
            }
            _worker = std::thread([this]() {
                auto src = get_src_pad("src");
                while (true) {
                    solis::PacketPtr pkt;
                    {
                        std::unique_lock<std::mutex> lock(_mtx);
                        _cv_not_empty.wait(lock, [this] { return !_queue.empty() || !_running; });
                        if (!_running && _queue.empty()) break;
                        pkt = std::move(_queue.front());
                        _queue.pop_front();
                        _cv_not_full.notify_one();
                    }
                    if (pkt && src) src->push(pkt);
                }
            });
        } else if (new_s < solis::State::SOLIS_PLAYING && _running) {
            {
                std::lock_guard<std::mutex> lock(_mtx);
                _running = false;
            }
            _cv_not_empty.notify_all();
            _cv_not_full.notify_all();
            if (_worker.joinable()) _worker.join();
        }
        return true;
    }

 private:
    void enqueue_packet(const solis::PacketPtr& pkt) {
        std::unique_lock<std::mutex> lock(_mtx);

        if (_max_size > 0 && _queue.size() >= _max_size) {
            if (_leaky == LeakyMode::UPSTREAM) {
                // Drop incoming (newest) packet immediately without blocking
                return;
            }

            if (_leaky == LeakyMode::DOWNSTREAM) {
                // Evict oldest packet(s) to make room for the newest packet
                while (_queue.size() >= _max_size && !_queue.empty()) {
                    _queue.pop_front();
                }
            } else {
                // LeakyMode::NONE: block until space frees up or queue stops
                _cv_not_full.wait(lock, [this] {
                    return _max_size == 0 || _queue.size() < _max_size || _leaky != LeakyMode::NONE || !_running;
                });
                if (!_running) return;

                // Re-check if leaky mode changed while waiting
                if (_max_size > 0 && _queue.size() >= _max_size) {
                    if (_leaky == LeakyMode::UPSTREAM) return;
                    if (_leaky == LeakyMode::DOWNSTREAM && !_queue.empty()) {
                        _queue.pop_front();
                    }
                }
            }
        }

        _queue.push_back(pkt);  // Increase ref-count of pkt
        _cv_not_empty.notify_one();
    }

    size_t                       _max_size{1024};
    LeakyMode                    _leaky{LeakyMode::NONE};
    std::deque<solis::PacketPtr> _queue;
    std::mutex                   _mtx;
    std::condition_variable      _cv_not_empty;
    std::condition_variable      _cv_not_full;
    std::atomic<bool>            _running{false};
    std::thread                  _worker;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    Queue, "queue", SOLIS_PLUGIN_API_VERSION_STR, "Thread-decoupling bounded packet queue", "SOLIS Core Team",
    SOLIS_PROPERTY("max-size", "uint64", "1024", "Maximum number of buffered packets (0 = unbounded)"),
    SOLIS_PROPERTY("leaky", "string", "\"none\"",
                   "Behavior when full: \"none\" (block), \"upstream\" (drop newest), \"downstream\" (drop oldest)"))

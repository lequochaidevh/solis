#include "plugin/plugin_abi.hpp"
#include <deque>
#include <mutex>
#include <condition_variable>
#include <thread>
#include <atomic>

class QueueElement : public solis::Element {
 public:
    explicit QueueElement(std::string name) : Element(std::move(name)) {
        auto src = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(src);

        auto sink = std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                     [this](const solis::PacketPtr& pkt) {
                                                         std::lock_guard<std::mutex> lock(_mtx);
                                                         if (_queue.size() < _max_size) {
                                                             _queue.push_back(pkt);
                                                             _cv.notify_one();
                                                         }
                                                     });
        add_sink_pad(sink);
    }

    ~QueueElement() override { set_state(solis::State::STATE_NULL); }

 protected:
    bool on_state_change(solis::State old_s, solis::State new_s) override {
        if (new_s == solis::State::STATE_PLAYING && !_running) {
            _running = true;
            _worker  = std::thread([this]() {
                auto src = get_src_pad("src");
                while (_running) {
                    solis::PacketPtr pkt;
                    {
                        std::unique_lock<std::mutex> lock(_mtx);
                        _cv.wait(lock, [this] { return !_queue.empty() || !_running; });
                        if (!_running && _queue.empty()) break;
                        pkt = std::move(_queue.front());
                        _queue.pop_front();
                    }
                    if (pkt && src) src->push(pkt);
                }
            });
        } else if (new_s < solis::State::STATE_PLAYING && _running) {
            {
                std::lock_guard<std::mutex> lock(_mtx);
                _running = false;
            }
            _cv.notify_all();
            if (_worker.joinable()) _worker.join();
        }
        return true;
    }

 private:
    size_t                       _max_size{1024};
    std::deque<solis::PacketPtr> _queue;
    std::mutex                   _mtx;
    std::condition_variable      _cv;
    std::atomic<bool>            _running{false};
    std::thread                  _worker;
};

SOLIS_DEFINE_PLUGIN(QueueElement, "queue", "0.0.1", "Thread decoupling packet queue", "SOLIS Team")

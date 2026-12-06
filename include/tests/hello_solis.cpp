// g++ -std=c++17 -pthread hello_solis.cpp -I../../include -o build/hello_solis && ./build/hello_solis

#include "core/element.hpp"
#include <iostream>
#include <thread>
#include <atomic>

using namespace solis;

// Dummy Data
struct ImuData {
    float accel_x, accel_y, accel_z;
};

// 1. Source Element: Create
class ImuSource : public Element {
 public:
    ImuSource(std::string name) : Element(std::move(name)) {
        add_src_pad(std::make_shared<SrcPad>("src", TypeDescriptor("sensor/imu"), this));
    }

    ~ImuSource() override { set_state(State::STATE_NULL); }

 protected:
    bool on_state_change(State old_s, State new_s) override {
        if (new_s == State::STATE_PLAYING && !_running) {
            _running = true;
            _worker  = std::thread([this]() {
                float val = 0.0f;
                while (_running) {
                    auto data = std::make_shared<ImuData>(ImuData{val, 0.0f, 9.81f});
                    auto pkt  = Packet::make(data, "sensor/imu");
                    get_src_pad("src")->push(pkt);
                    val += 0.1f;
                    std::this_thread::sleep_for(std::chrono::milliseconds(200));
                }
            });
        } else if (new_s < State::STATE_PLAYING && _running) {
            _running = false;
            if (_worker.joinable()) _worker.join();
        }
        return true;
    }

 private:
    std::atomic<bool> _running{false};
    std::thread       _worker;
};

// 2. Sink Element: get and process the data
class ConsoleSink : public Element {
 public:
    ConsoleSink(std::string name) : Element(std::move(name)) {
        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("sensor/imu"), this,
                                               [this](const PacketPtr& pkt) { this->on_packet(pkt); }));
    }

 private:
    void on_packet(const PacketPtr& pkt) {
        auto imu = pkt->get<ImuData>();
        std::cout << "[" << _name << "] TS=" << pkt->timestamp_ns << " | AccelX=" << imu->accel_x << "\n";
    }
};

int main() {
    ImuSource   src("imu_0");
    ConsoleSink sink("console_0");

    // Check Type Negotiation when link
    if (!src.link_to(sink)) {
        std::cerr << "Failed to link elements: incompatible types!\n";
        return -1;
    }

    src.set_state(State::STATE_PLAYING);
    sink.set_state(State::STATE_PLAYING);

    std::this_thread::sleep_for(std::chrono::seconds(1));

    src.set_state(State::STATE_NULL);
    sink.set_state(State::STATE_NULL);
    return 0;
}
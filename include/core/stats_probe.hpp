#pragma once

#include "packet.hpp"
#include "pad.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

namespace solis {

struct PadStatsState {
    std::string           label;
    std::atomic<uint64_t> total_packets{0};
    std::atomic<uint64_t> total_bytes{0};
    std::atomic<uint64_t> total_latency_ns{0};
    std::atomic<uint64_t> max_latency_ns{0};
};

class StatsProbeHandle {
 public:
    StatsProbeHandle(std::shared_ptr<PadStatsState> state, int interval_ms)
        : _state(std::move(state)), _interval_ms(interval_ms > 0 ? interval_ms : 1000) {
        _reporter = std::thread(&StatsProbeHandle::report_loop, this);
    }
    ~StatsProbeHandle() { stop(); }
    StatsProbeHandle(const StatsProbeHandle&) = delete;
    StatsProbeHandle& operator=(const StatsProbeHandle&) = delete;
    void              stop();

 private:
    void report_loop();

    std::shared_ptr<PadStatsState> _state;
    int                            _interval_ms{1000};
    std::atomic<bool>              _stopped{false};
    std::thread                    _reporter;
};

// Attach a zero-overhead atomic stats probe to any SrcPad or SinkPad
inline std::unique_ptr<StatsProbeHandle> attach_stats_probe(const std::shared_ptr<Pad>& pad,
                                                            const std::string& label = "", int interval_ms = 1000) {
    if (!pad) return nullptr;

    auto state   = std::make_shared<PadStatsState>();
    state->label = label.empty() ? pad->name() : label;

    pad->add_probe([state](const PacketPtr& pkt) -> Pad::CallbackReturnState {
        if (!pkt) return static_cast<Pad::CallbackReturnState>(0);

        const uint64_t now_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        const uint64_t ts     = pkt->timestamp_ns();
        const uint64_t lat_ns = (now_ns >= ts && ts > 0) ? (now_ns - ts) : 0;

        state->total_packets.fetch_add(1, std::memory_order_relaxed);
        state->total_bytes.fetch_add(pkt->size_bytes(), std::memory_order_relaxed);
        state->total_latency_ns.fetch_add(lat_ns, std::memory_order_relaxed);

        uint64_t prev_max = state->max_latency_ns.load(std::memory_order_relaxed);
        while (lat_ns > prev_max && !state->max_latency_ns.compare_exchange_weak(
                                        prev_max, lat_ns, std::memory_order_relaxed, std::memory_order_relaxed)) {
        }

        return static_cast<Pad::CallbackReturnState>(0);
    });

    return std::make_unique<StatsProbeHandle>(std::move(state), interval_ms);
}

}  // namespace solis

#include "stats_probe.hpp"

void solis::StatsProbeHandle::stop() {
    if (_stopped.exchange(true, std::memory_order_acq_rel)) return;
    if (_reporter.joinable()) {
        _reporter.join();
    }
}

void solis::StatsProbeHandle::report_loop() {
    uint64_t prev_pkts   = 0;
    uint64_t prev_bytes  = 0;
    uint64_t prev_lat_ns = 0;
    auto     prev_time   = std::chrono::steady_clock::now();

    while (!_stopped.load(std::memory_order_acquire)) {
        int remaining = _interval_ms;
        while (remaining > 0 && !_stopped.load(std::memory_order_acquire)) {
            int step = (remaining > 50) ? 50 : remaining;
            std::this_thread::sleep_for(std::chrono::milliseconds(step));
            remaining -= step;
        }
        if (_stopped.load(std::memory_order_acquire)) break;

        const auto   now    = std::chrono::steady_clock::now();
        const double dt_sec = std::chrono::duration_cast<std::chrono::duration<double>>(now - prev_time).count();
        if (dt_sec <= 0.0) continue;

        const uint64_t cur_pkts   = _state->total_packets.load(std::memory_order_relaxed);
        const uint64_t cur_bytes  = _state->total_bytes.load(std::memory_order_relaxed);
        const uint64_t cur_lat_ns = _state->total_latency_ns.load(std::memory_order_relaxed);
        const uint64_t max_lat_ns = _state->max_latency_ns.exchange(0, std::memory_order_relaxed);

        const uint64_t d_pkts   = cur_pkts - prev_pkts;
        const uint64_t d_bytes  = cur_bytes - prev_bytes;
        const uint64_t d_lat_ns = cur_lat_ns - prev_lat_ns;

        const double pps  = static_cast<double>(d_pkts) / dt_sec;
        const double mbps = (static_cast<double>(d_bytes) / (1024.0 * 1024.0)) / dt_sec;
        const double avg_lat_ms =
            (d_pkts > 0) ? (static_cast<double>(d_lat_ns) / static_cast<double>(d_pkts)) / 1e6 : 0.0;
        const double max_lat_ms = static_cast<double>(max_lat_ns) / 1e6;

        char line[256];
        std::snprintf(
            line, sizeof(line), "[STATS] %-20s | %10.1f pkt/s | %8.3f MB/s | lat avg=%.3f ms max=%.3f ms | total=%llu",
            _state->label.c_str(), pps, mbps, avg_lat_ms, max_lat_ms, static_cast<unsigned long long>(cur_pkts));
        std::cerr << line << "\n";

        prev_pkts   = cur_pkts;
        prev_bytes  = cur_bytes;
        prev_lat_ns = cur_lat_ns;
        prev_time   = now;
    }
}

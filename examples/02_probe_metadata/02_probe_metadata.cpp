#include "core/pipeline.hpp"
#include "core/plugin_manager.hpp"
#include "../print_color.hpp"

#include <atomic>
#include <chrono>
#include <iostream>
#include <memory>
#include <string>
#include <thread>

// Arbitrary custom C++ struct attached zero-copy via Packet::meta
struct TelemetryMeta {
    uint64_t seq;
    double   cpu_temp_c;
    bool     is_priority;
};

int main() {
    EXAMPLE_LOG("Pad Probe & Custom Struct Metadata Example");

    solis::PluginManager::instance().load_default_paths();

    std::string err;
    auto        pipeline = solis::Pipeline::parse_launch(
        "timer-src name=src interval_ms=300 message=SensorTick ! queue ! identity name=proc ! console-sink name=sink",
        &err);

    if (!pipeline) {
        std::cerr << "Failed to build pipeline: " << err << "\n";
        return 1;
    }

    auto src  = pipeline->get_element_by_name("src");
    auto sink = pipeline->get_element_by_name("sink");

    std::atomic<uint64_t> packet_seq{0};

    // 1. Attach a probe on the source's SrcPad to inject custom struct metadata
    uint64_t src_probe_id = 0;
    if (src && src->get_src_pad()) {
        src_probe_id = src->get_src_pad()->add_probe([&packet_seq](const solis::PacketPtr& pkt) {
            // Shallow clone before mutating so shared packets on other branches stay untouched
            std::cout << "[Src Probe] Triggered!\n";
            auto out_pkt = pkt;
            solis::Packet::make_writable(out_pkt);

            uint64_t current_seq = packet_seq.fetch_add(1, std::memory_order_relaxed);
            auto     meta        = std::make_shared<TelemetryMeta>(
                TelemetryMeta{current_seq, 42.5 + static_cast<double>(current_seq), (current_seq % 2 == 0)});

            pkt->set_meta("telemetry", meta);
            return true;  // Forward packet downstream
        });
    }

    // 2. Attach a probe on the sink's SinkPad to read metadata (and optionally filter packets)
    if (sink && sink->get_sink_pad()) {
        sink->get_sink_pad()->add_probe([](const solis::PacketPtr& pkt) {
            std::cout << "[Sink Probe] Triggered! meta_count=" << pkt->meta.size() << "\n";
            if (auto meta = pkt->get_meta<TelemetryMeta>("telemetry")) {
                std::cout << "[Sink Probe] seq=" << meta->seq << " temp=" << meta->cpu_temp_c << "C"
                          << " priority=" << (meta->is_priority ? "YES" : "NO") << "\n";

                // Example: Drop odd-numbered packets at the sink
                if (!meta->is_priority) {
                    std::cout << "[Sink Probe] Dropping non-priority packet seq=" << meta->seq << "\n";
                    return false;
                }
            }
            return true;
        });
    }

    // Start pipeline
    pipeline->set_state(solis::State::SOLIS_PLAYING);
    std::this_thread::sleep_for(std::chrono::seconds(3));

    // Optional: Remove probe cleanly before stopping
    if (src && src->get_src_pad() && src_probe_id != 0) {
        src->get_src_pad()->remove_probe(src_probe_id);
    }

    pipeline->set_state(solis::State::SOLIS_NULL);
    return 0;
}

#include "pipeline.hpp"
#include "plugin_manager.hpp"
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
        "timersrc name=src interval-ms=700 message=SensorTick ! queue ! identity name=proc ! consolesink name=sink",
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
            uint64_t current_seq = packet_seq.fetch_add(1, std::memory_order_relaxed);
            auto     meta        = std::make_shared<TelemetryMeta>(
                TelemetryMeta{current_seq, 42.5 + static_cast<double>(current_seq), (current_seq % 2 == 0)});

            pkt->append_meta(meta);
            std::cout << "\n[Src Probe] Attached seq=" << current_seq << "\n";
            return solis::Pad::CallbackReturnState::Continue;
        });
    }

    // 2. Attach a probe on the sink's SinkPad to read metadata (and optionally filter packets)
    if (sink && sink->get_sink_pad()) {
        sink->get_sink_pad()->add_probe([](const solis::PacketPtr& pkt) {
            if (auto meta = pkt->get_meta<TelemetryMeta>()) {
                std::cout << "[Sink Probe] seq=" << meta->seq << " temp=" << meta->cpu_temp_c << "C"
                          << " priority=" << (meta->is_priority ? "YES" : "NO") << "\n";

                if (!meta->is_priority) {
                    std::cout << "\t\t\t[Sink Probe] Dropping non-priority packet seq=" << meta->seq << "\n";
                    return solis::Pad::CallbackReturnState::DropData;
                }
            }
            return solis::Pad::CallbackReturnState::Continue;
        });
    }

    const auto res = solis::chain(
        [&] {
            // Start pipeline
            return pipeline->set_state(solis::State::SOLIS_PLAYING);
        },
        [&] {
            std::this_thread::sleep_for(std::chrono::seconds(5));

            // Optional: Remove probe cleanly before stopping
            if (src && src->get_src_pad() && src_probe_id != 0) {
                src->get_src_pad()->remove_probe(src_probe_id);
            }
            return pipeline->set_state(solis::State::SOLIS_NULL);
        });

    return solis::report(res, "pipeline lifecycle") ? 0 : 1;
}

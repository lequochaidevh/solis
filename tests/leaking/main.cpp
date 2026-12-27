#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "core/pipeline.hpp"
#include "core/plugin_manager.hpp"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

struct ImuSample {
    uint64_t seq{0};
    double   ax{0.0}, ay{0.0}, az{9.81};
    double   gx{0.0}, gy{0.0}, gz{0.0};
};

struct PoseSample {
    uint64_t seq{0};
    float    x{0.0f}, y{0.0f}, z{0.0f};
};

// Custom consumer element that mutates Packet via CoW and verifies branch isolation
class MutatingVerifierSink : public solis::Element {
 public:
    MutatingVerifierSink(std::string name, int branch_id, std::atomic<uint64_t>& rx_counter,
                         std::atomic<uint64_t>& error_counter)
        : Element(std::move(name)), _branch_id(branch_id), _rx_counter(rx_counter), _error_counter(error_counter) {
        auto sink = std::make_shared<solis::SinkPad>(
            "sink", solis::TypeDescriptor("any"), this, [this](const solis::PacketPtr& in_pkt) {
                if (!in_pkt || !in_pkt->has_data()) {
                    _error_counter.fetch_add(1, std::memory_order_relaxed);
                    return;
                }

                // Make local writable copy for metadata and payload CoW tests
                solis::PacketPtr pkt = in_pkt;
                solis::Packet::make_writable(pkt);

                pkt->append_meta<std::string>(std::make_shared<std::string>("branch_" + std::to_string(_branch_id)),
                                              "trace");

                // Verify metadata did not leak from sibling branches
                auto traces = pkt->get_all_meta<std::string>("trace");
                if (traces.size() != 1 || *traces[0] != ("branch_" + std::to_string(_branch_id))) {
                    _error_counter.fetch_add(1, std::memory_order_relaxed);
                }

                // Trigger Copy-on-Write payload mutation when shared across branches
                if (pkt->type().name == "sensor.imu") {
                    auto mutable_imu = solis::Packet::make_writable<ImuSample>(pkt);
                    if (!mutable_imu || mutable_imu->az != 9.81) {
                        _error_counter.fetch_add(1, std::memory_order_relaxed);
                    } else {
                        // Mutate local CoW copy; sibling branches must still see az == 9.81
                        mutable_imu->az += static_cast<double>(_branch_id + 1);
                    }
                } else if (pkt->type().name == "sensor.pose") {
                    auto mutable_pose = solis::Packet::make_writable<PoseSample>(pkt);
                    if (!mutable_pose || mutable_pose->z != 1.5f) {
                        _error_counter.fetch_add(1, std::memory_order_relaxed);
                    } else {
                        mutable_pose->z += static_cast<float>(_branch_id + 1);
                    }
                }

                _rx_counter.fetch_add(1, std::memory_order_relaxed);
            });
        add_sink_pad(sink);
    }

 private:
    int                    _branch_id;
    std::atomic<uint64_t>& _rx_counter;
    std::atomic<uint64_t>& _error_counter;
};

int main(int argc, char** argv) {
    const int cycles             = (argc > 1) ? std::stoi(argv[1]) : 3;
    const int packets_per_thread = (argc > 2) ? std::stoi(argv[2]) : 5000;
    const int num_producers      = 4;

    solis::PluginManager::instance().load_default_paths();

    std::atomic<uint64_t> total_rx{0};
    std::atomic<uint64_t> total_errors{0};

    for (int cycle = 1; cycle <= cycles; ++cycle) {
        std::cout << "[Cycle " << cycle << "/" << cycles << "] Building multi-branch pipeline...\n";

        auto pipeline = std::make_shared<solis::Pipeline>("stress_pipeline");

        // Entry queue -> Tee -> 3 parallel Queues (none, upstream, downstream) -> Router -> Verifier Sinks
        auto entry_q = solis::PluginManager::instance().create_element("queue", "entry_q");
        entry_q->set_property("max-size", "2048");
        entry_q->set_property("leaky", "none");

        auto tee = solis::PluginManager::instance().create_element("tee", "main_tee");

        auto q_branch0 = solis::PluginManager::instance().create_element("queue", "q_none");
        q_branch0->set_property("max-size", "512");
        q_branch0->set_property("leaky", "none");

        auto q_branch1 = solis::PluginManager::instance().create_element("queue", "q_upstream");
        q_branch1->set_property("max-size", "256");
        q_branch1->set_property("leaky", "upstream");

        auto q_branch2 = solis::PluginManager::instance().create_element("queue", "q_downstream");
        q_branch2->set_property("max-size", "256");
        q_branch2->set_property("leaky", "downstream");

        auto router = solis::PluginManager::instance().create_element("router", "topic_router");
        router->set_property("routes", "sensor.*:src_0; sensor.imu:src_1; telemetry.*:src_1; any:src_2");

        auto sink0 = std::make_shared<MutatingVerifierSink>("verifier_0", 0, total_rx, total_errors);
        auto sink1 = std::make_shared<MutatingVerifierSink>("verifier_1", 1, total_rx, total_errors);
        auto sink2 = std::make_shared<MutatingVerifierSink>("verifier_2", 2, total_rx, total_errors);
        auto sink3 = std::make_shared<MutatingVerifierSink>("verifier_3", 3, total_rx, total_errors);

        pipeline->add_element(entry_q);
        pipeline->add_element(tee);
        pipeline->add_element(q_branch0);
        pipeline->add_element(q_branch1);
        pipeline->add_element(q_branch2);
        pipeline->add_element(router);
        pipeline->add_element(sink0);
        pipeline->add_element(sink1);
        pipeline->add_element(sink2);
        pipeline->add_element(sink3);

        // Link topology
        assert(entry_q->link_to(*tee));

        auto tee_src0 = tee->request_src_pad("src");
        auto tee_src1 = tee->request_src_pad("src");
        auto tee_src2 = tee->request_src_pad("src");
        assert(tee_src0 && tee_src0->link(q_branch0->get_sink_pad("sink")));
        assert(tee_src1 && tee_src1->link(q_branch1->get_sink_pad("sink")));
        assert(tee_src2 && tee_src2->link(q_branch2->get_sink_pad("sink")));

        // Branch 0 -> sink0 directly (parallel CoW against router branches)
        assert(q_branch0->link_to(*sink0));

        // Branch 1 & Branch 2 -> Router sink_0 & sink_1
        auto r_sink0 = router->request_sink_pad("sink");
        auto r_sink1 = router->request_sink_pad("sink");
        assert(q_branch1->get_src_pad("src")->link(r_sink0));
        assert(q_branch2->get_src_pad("src")->link(r_sink1));

        // Router src_0, src_1, src_2 -> sink1, sink2, sink3
        auto r_src0 = router->request_src_pad("src");
        auto r_src1 = router->request_src_pad("src");
        auto r_src2 = router->request_src_pad("src");
        assert(r_src0 && r_src0->link(sink1->get_sink_pad("sink")));
        assert(r_src1 && r_src1->link(sink2->get_sink_pad("sink")));
        assert(r_src2 && r_src2->link(sink3->get_sink_pad("sink")));

        assert(pipeline->set_state(solis::State::SOLIS_PLAYING));

        // Launch 4 concurrent burst producer threads pushing into entry_q
        auto                     entry_sink = entry_q->get_sink_pad("sink");
        std::vector<std::thread> producers;
        for (int t = 0; t < num_producers; ++t) {
            producers.emplace_back([&, t]() {
                for (int i = 0; i < packets_per_thread; ++i) {
                    const uint64_t   seq = static_cast<uint64_t>(t * packets_per_thread + i);
                    solis::PacketPtr pkt;

                    if (i % 3 == 0) {
                        auto imu = std::make_shared<ImuSample>();
                        imu->seq = seq;
                        imu->az  = 9.81;
                        pkt      = solis::Packet::make<ImuSample>(std::move(imu), "sensor.imu");
                    } else if (i % 3 == 1) {
                        auto pose = std::make_shared<PoseSample>();
                        pose->seq = seq;
                        pose->z   = 1.5f;
                        pkt       = solis::Packet::make<PoseSample>(std::move(pose), "sensor.pose");
                    } else {
                        auto txt = std::make_shared<std::string>("status_ok_" + std::to_string(seq));
                        pkt      = solis::Packet::make<std::string>(std::move(txt), "telemetry.status");
                    }

                    pkt->append_meta<uint64_t>(std::make_shared<uint64_t>(seq), "origin_seq");
                    entry_sink->receive(pkt);
                }
            });
        }

        for (auto& th : producers) {
            th.join();
        }

        // Allow queues to drain briefly before testing clean teardown under load
        std::this_thread::sleep_for(std::chrono::milliseconds(150));

        // Clean teardown -> SOLIS_NULL
        assert(pipeline->set_state(solis::State::SOLIS_NULL));

        // Drain bus messages
        auto bus = pipeline->get_bus();
        while (auto msg = bus->pop()) {
            if (msg->type == solis::MessageType::ERROR) {
                std::cerr << "[BUS ERROR] " << msg->text << "\n";
                total_errors.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }

    std::cout << "Stress test completed | Total verified branch deliveries: " << total_rx.load()
              << " | Errors: " << total_errors.load() << "\n";

    return (total_errors.load() == 0) ? 0 : 1;
}

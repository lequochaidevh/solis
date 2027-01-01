#include "pipeline.hpp"
#include "bus.hpp"
#include "stats_probe.hpp"
#include <iostream>
#include <vector>
#include <unordered_map>
#include <sstream>
#include <csignal>
#include <atomic>
#include <thread>

std::atomic<bool> g_quit{false};
void              handle_sigint(int) { g_quit = true; }

using namespace solis;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: solis-launch <elem1 [k=v ...]> ! <elem2> ...\n";
        return 1;
    }

    std::signal(SIGINT, handle_sigint);
    solis::PluginManager::instance().load_default_paths();

    bool        dump_mermaid = false;
    std::string mermaid_dir  = "LR";
    // Forward CLI arguments directly to Pipeline::parse_tokens
    bool                     enable_stats      = false;
    int                      stats_interval_ms = 1000;
    std::vector<std::string> pipeline_tokens;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "--stats") {
            enable_stats = true;
        } else if (arg.rfind("--stats=", 0) == 0) {
            enable_stats = true;
            try {
                stats_interval_ms = std::stoi(arg.substr(8));
            } catch (...) {
            }
        } else if (arg == "--mermaid") {
            dump_mermaid = true;
        } else if (arg.rfind("--mermaid=", 0) == 0) {
            dump_mermaid = true;
            mermaid_dir  = arg.substr(10);
        } else {
            pipeline_tokens.push_back(std::move(arg));
        }
    }

    std::string err;

    auto pipeline = solis::Pipeline::parse_tokens(pipeline_tokens, &err);
    if (!pipeline) {
        std::cerr << "Pipeline error: " << err << "\n";
        return 1;
    }

    auto bus = pipeline->get_bus();

    // Push Watch: prints log immediately on the posting thread with zero queue latency
    auto watch_id = bus->add_watch(
        [](const solis::MessagePtr& msg) -> bool {
            if (!msg) return true;
            LogConfig::instance().print_bus_message(*msg);
            if (msg->type == solis::MessageType::ERROR || msg->type == solis::MessageType::EOS) {
                g_quit = true;
                return false;  // Unregister watch once terminal ERROR/EOS is received
            }
            return true;  // Keep watch active
        },
        solis::MessageType::ANY);

    std::vector<std::unique_ptr<solis::StatsProbeHandle>> stat_probes;
    if (enable_stats) {
        pipeline->for_each_element([&](const auto& elem) {
            if (!elem->has_src_pads()) {
                elem->for_each_sink_pad([&](const auto& sink_pad) {
                    stat_probes.push_back(
                        solis::attach_stats_probe(sink_pad, elem->name() + ":" + sink_pad->name(), stats_interval_ms));
                });
            }
        });
    }

    if (dump_mermaid) {
        std::cout << pipeline->to_mermaid("LR", true);
        return 0;
    }

    // Start pipeline execution
    std::cout << "Setting pipeline to READY... \n";
    if (auto result = pipeline->set_state(solis::State::SOLIS_READY); is_err(result)) {
        std::cerr << "Failed to set pipeline state to READY\n";
        std::cerr << result_to_string(result) << "\n";
        return 1;
    }

    // Start pipeline execution
    std::cout << "Setting pipeline to PLAYING... (Press Ctrl+C to stop)\n";
    if (auto result = pipeline->set_state(solis::State::SOLIS_PLAYING); is_err(result)) {
        std::cerr << "Failed to set pipeline state to PLAYING\n";
        std::cerr << result_to_string(result) << "\n";
        return 1;
    }

    while (!g_quit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    bus->remove_watch(watch_id);

    // Graceful shutdown
    std::cout << "\nStopping pipeline...\n";
    if (auto result = pipeline->set_state(solis::State::SOLIS_NULL); is_err(result)) {
        std::cerr << "Failed to set pipeline state to NULL\n";
        std::cerr << result_to_string(result) << "\n";
        return 1;
    }

    return 0;
}

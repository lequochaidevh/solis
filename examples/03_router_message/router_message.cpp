#include "pipeline.hpp"
#include "plugin_manager.hpp"
#include "../print_color.hpp"

#include <chrono>
#include <iostream>
#include <string>
#include <thread>

int main(int argc, char* argv[]) {
    EXAMPLE_LOG("Many-to-Many Router Pipeline Example (2 Sources -> Router -> 2 Branches)");

    solis::PluginManager::instance().load_default_paths();
    // Resolve router.json next to the executable binary regardless of current working directory
    std::filesystem::path exe_dir  = std::filesystem::weakly_canonical(argv[0]).parent_path();
    std::string           conf_str = (exe_dir / "router.json").string();

    // Pipeline description:
    // 1. Two independent timer sources (src_fast, src_slow) feed into the same router
    // 2. Router routes "text/plain" packets to both src_0 and src_1
    // 3. Branch 1 (src_0) passes through queue + identity (proc_a) -> consolesink (sink_a)
    // 4. Branch 2 (src_1) passes through identity (proc_b) -> consolesink (sink_b)
    const std::string pipeline_desc =
        "timersrc name=src_fast interval-ms=100 message=FastSensor ! "
        "router name=r config=\"" +
        conf_str +
        "\" "
        "timersrc name=src_slow interval-ms=300 message=SlowSensor ! r. "
        "r.src_0 ! queue ! identity name=proc_a ! consolesink name=sink_a "
        "r.src_1 ! identity name=proc_b ! consolesink name=sink_b";

    std::string err;
    auto        pipeline = solis::Pipeline::parse_launch(pipeline_desc, &err);

    if (!pipeline) {
        std::cerr << "Failed to build pipeline: " << err << "\n";
        return 1;
    }

    auto bus = pipeline->get_bus();

    // Push Watch: prints log immediately on the posting thread with zero queue latency
    auto watch_id = bus->add_watch(
        [](const solis::MessagePtr& msg) -> bool {
            if (!msg) return true;
            solis::LogConfig::instance().print_bus_message(*msg);
            if (msg->type == solis::MessageType::ERROR || msg->type == solis::MessageType::EOS) {
                return false;  // Unregister watch once terminal ERROR/EOS is received
            }
            return true;  // Keep watch active
        },
        solis::MessageType::ANY);

    const auto res = solis::chain(
        [&] {
            EXAMPLE_LOG("Starting pipeline...");
            return pipeline->set_state(solis::State::SOLIS_PLAYING);
        },
        [&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            // Optional: Remove probe cleanly before stopping
            if (auto slow_src = pipeline->get_element_by_name("src_slow")) {
                EXAMPLE_LOG("Updating src_slow message at runtime...");
                return slow_src->set_property("message", "SlowSensor_Updated");
            }

            EXAMPLE_LOG("Error: Stop pipeline...");
            return pipeline->set_state(solis::State::SOLIS_NULL);
        },
        [&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            EXAMPLE_LOG("Stop pipeline...");
            return pipeline->set_state(solis::State::SOLIS_NULL);
        });

    return solis::report(res, "pipeline lifecycle") ? 0 : 1;
}
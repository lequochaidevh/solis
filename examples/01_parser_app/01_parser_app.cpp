#include "core/pipeline.hpp"
#include "../print_color.hpp"
#include <thread>

int main() {
    EXAMPLE_LOG("Buffer pipeline (5 iterations with runtime property update)");

    solis::PluginManager::instance().load_default_paths();

    std::string err;
    auto        pipeline = solis::Pipeline::parse_launch(
        "timer-src name=src interval_ms=400 message=FromUserApp ! queue ! identity ! console-sink", &err);

    if (!pipeline) {
        std::cerr << "Failed to build pipeline: " << err << "\n";
        return 1;
    }

    pipeline->set_state(solis::State::SOLIS_PLAYING);
    std::this_thread::sleep_for(std::chrono::seconds(1));

    // Update element property dynamically while the pipeline is running
    if (auto src = pipeline->get_element_by_name("src")) {
        src->set_property("message", "UpdatedRuntime");
    }

    std::this_thread::sleep_for(std::chrono::seconds(1));
    pipeline->set_state(solis::State::SOLIS_NULL);
    return 0;
}

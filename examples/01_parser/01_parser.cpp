#include "pipeline.hpp"
#include "../print_color.hpp"
#include <thread>

int main() {
    EXAMPLE_LOG("Buffer pipeline (5 iterations with runtime property update)");

    solis::PluginManager::instance().load_default_paths();

    std::string err;
    auto        pipeline = solis::Pipeline::parse_launch(
        "timersrc name=src interval-ms=400 message=FromUserApp ! queue ! identity ! consolesink", &err);

    if (!pipeline) {
        std::cerr << "Failed to build pipeline: " << err << "\n";
        return 1;
    }

    if (auto result = pipeline->set_state(solis::State::SOLIS_PLAYING); is_err(result)) {
        std::cerr << result_to_string(result) << "\n";
    }
    std::this_thread::sleep_for(std::chrono::seconds(1));

    // Update element property dynamically while the pipeline is running
    if (auto src = pipeline->get_element_by_name("src")) {
        if (auto result = src->set_property("message", "UpdatedRuntime"); is_err(result)) {
            std::cerr << result_to_string(result) << "\n";
        }
    }

    std::this_thread::sleep_for(std::chrono::seconds(1));
    if (auto result = pipeline->set_state(solis::State::SOLIS_NULL); is_err(result)) {
        std::cerr << result_to_string(result) << "\n";
    }
    return 0;
}

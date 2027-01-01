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

    const auto res =
        solis::chain([&] { return pipeline->set_state(solis::State::SOLIS_PLAYING); },
                     [&] {
                         std::this_thread::sleep_for(std::chrono::seconds(1));
                         auto src = pipeline->get_element_by_name("src");
                         return src ? src->set_property("message", "UpdatedRuntime") : solis::Result::ElementNotFound;
                     },
                     [&] {
                         std::this_thread::sleep_for(std::chrono::seconds(1));
                         return pipeline->set_state(solis::State::SOLIS_NULL);
                     });

    return solis::report(res, "pipeline lifecycle") ? 0 : 1;
}

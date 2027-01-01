#include "elements_interface.hpp"

int main() {
    auto& pm = solis::PluginManager::instance();
    pm.load_default_paths();

    solis::Pipeline pipe("demo");

    // 1. Create elements with full IDE autocomplete & compile-time type safety
    auto timer = solis::gen::Timersrc::create("src");
    auto sink  = solis::gen::Consolesink::create("out");

    // 2. Chain configuration, linking, and state transitions with solis::Result
    const auto res =
        solis::chain([&] { return timer.set_interval_ms(500); }, [&] { return timer.set_message("HELLO_SOLIS"); },
                     [&] { return sink.set_max_bytes(256); },
                     [&] {
                         pipe.add_element(timer.raw());
                         return solis::Result::Ok;
                     },
                     [&] {
                         pipe.add_element(sink.raw());
                         return solis::Result::Ok;
                     },
                     [&] { return timer.link_to(sink); }, [&] { return pipe.set_state(solis::State::SOLIS_PLAYING); });

    if (!solis::report(res, "start demo pipeline")) {
        return 1;
    }

    return 0;
}
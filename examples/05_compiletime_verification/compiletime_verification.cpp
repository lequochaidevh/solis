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

    // 1. Validate the entire pipeline expression at COMPILE TIME:
    //    - Syntax errors ('! !', missing element, unterminated quotes) -> Compile error!
    //    - Unknown plugin name ('timerscr') -> Compile error!
    //    - Unknown property key ('interval_ms') -> Compile error!
    //    - Invalid value type ('interval-ms=abc' or 'format=xml') -> Compile error!
    constexpr auto kPipelineExpr = solis::gen::compile_launch(
        "timersrc name=sensor interval-ms=500 message=\"HELLO SOLIS\" ! "
        "tee name=t "
        "t. ! queue ! consolesink name=raw_out format=text "
        "t. ! queue ! consolesink name=hex_out format=hex max-bytes=64");
    static_assert(kPipelineExpr.valid, "SOLIS Pipeline expression failed compile-time validation!");

    // 2. Instantiate the actual Pipeline at RUNTIME (zero string-parsing overhead):
    const auto kPipe = solis::gen::instantiate_launch(kPipelineExpr);
    if (!kPipe) {
        return 1;
    }

    // 3. Start the Pipeline and report solis::Result:
    if (!solis::report(kPipe->set_state(solis::State::SOLIS_PLAYING), "start pipeline")) {
        return 1;
    }

    return 0;
}
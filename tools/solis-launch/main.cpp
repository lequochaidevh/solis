#include "pipeline.hpp"
#include "bus.hpp"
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

    // Forward CLI arguments directly to Pipeline::parse_tokens
    std::vector<std::string> tokens(argv + 1, argv + argc);
    std::string              err;
    auto                     pipeline = solis::Pipeline::parse_tokens(tokens, &err);
    if (!pipeline) {
        std::cerr << "Pipeline error: " << err << "\n";
        return 1;
    }

    // Start pipeline execution
    std::cout << "Setting pipeline to READY... \n";
    if (!pipeline->set_state(solis::State::SOLIS_READY)) {
        std::cerr << "Failed to set pipeline state to READY\n";
        return 1;
    }

    // Start pipeline execution
    std::cout << "Setting pipeline to PLAYING... (Press Ctrl+C to stop)\n";
    if (!pipeline->set_state(solis::State::SOLIS_PLAYING)) {
        std::cerr << "Failed to set pipeline state to PLAYING\n";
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

    while (!g_quit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    bus->remove_watch(watch_id);

    // Graceful shutdown
    std::cout << "\nStopping pipeline...\n";
    pipeline->set_state(solis::State::SOLIS_NULL);
    return 0;
}

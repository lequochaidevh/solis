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
    std::cout << "Setting pipeline to PLAYING... (Press Ctrl+C to stop)\n";
    if (!pipeline->set_state(solis::State::SOLIS_PLAYING)) {
        std::cerr << "Failed to set pipeline state to PLAYING\n";
        return 1;
    }

    auto bus = pipeline->get_bus();
    while (!g_quit) {
        auto msg = bus->timed_pop(std::chrono::milliseconds(200),
                                  MessageType::ERROR | MessageType::EOS | MessageType::WARNING);
        if (!msg) continue;

        if (msg->type == MessageType::ERROR) {
            std::cerr << "[ERROR] from " << msg->source_name << ": " << msg->text << "\n";
            break;
        } else if (msg->type == MessageType::EOS) {
            std::cout << "[EOS] Stream finished from " << msg->source_name << "\n";
            break;
        } else if (msg->type == MessageType::WARNING) {
            std::cerr << "[WARN] from " << msg->source_name << ": " << msg->text << "\n";
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    // Graceful shutdown
    std::cout << "\nStopping pipeline...\n";
    pipeline->set_state(solis::State::SOLIS_NULL);
    return 0;
}

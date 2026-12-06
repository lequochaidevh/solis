#include "include/core/plugin_manager.hpp"
#include <iostream>
#include <vector>
#include <sstream>
#include <csignal>
#include <atomic>
#include <thread>

std::atomic<bool> g_quit{false};
void              handle_sigint(int) { g_quit = true; }

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: solis-launch <elem1 [k=v ...]> ! <elem2> ...\n";
        return 1;
    }

    std::signal(SIGINT, handle_sigint);
    auto& pm = solis::PluginManager::instance();
    pm.load_default_paths();

    // 1. Parse token with '!'
    std::vector<std::shared_ptr<solis::Element>> pipeline;
    std::shared_ptr<solis::Element>              current_elem = nullptr;

    for (int i = 1; i < argc; ++i) {
        std::string token = argv[i];
        if (token == "!") {
            if (!current_elem) {
                std::cerr << "Syntax error near '!'\n";
                return 1;
            }
            pipeline.push_back(current_elem);
            current_elem = nullptr;
            continue;
        }

        auto eq_pos = token.find('=');
        if (eq_pos == std::string::npos) {
            // new plugin name
            std::string inst_name = token + "_" + std::to_string(pipeline.size());
            current_elem          = pm.create_element(token, inst_name);
            if (!current_elem) {
                std::cerr << "Error: Unknown element '" << token << "'\n";
                return 1;
            }
        } else {
            // key=value for present element.
            if (!current_elem) {
                std::cerr << "Property '" << token << "' specified before element\n";
                return 1;
            }
            current_elem->set_property(token.substr(0, eq_pos), token.substr(eq_pos + 1));
        }
    }
    if (current_elem) pipeline.push_back(current_elem);

    // 2. Link elements
    for (size_t i = 0; i + 1 < pipeline.size(); ++i) {
        if (!pipeline[i]->link_to(*pipeline[i + 1])) {
            std::cerr << "Failed to link " << pipeline[i]->name() << " -> " << pipeline[i + 1]->name()
                      << " (Type mismatch)\n";
            return 1;
        }
    }

    // 3. Run pipeline.
    std::cout << "Setting pipeline to PLAYING... (Press Ctrl+C to stop)\n";
    for (auto it = pipeline.rbegin(); it != pipeline.rend(); ++it) {
        (*it)->set_state(solis::State::STATE_PLAYING);
    }

    while (!g_quit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "\nStopping pipeline...\n";
    for (auto& elem : pipeline) {
        elem->set_state(solis::State::STATE_NULL);
    }
    return 0;
}
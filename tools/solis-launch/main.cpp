#include "include/core/pipeline.hpp"
#include <iostream>
#include <vector>
#include <unordered_map>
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

    // 1. Parse token with '!' and branch references (e.g., 'name=t' and 't.')
    std::vector<std::shared_ptr<solis::Element>>                                             pipeline;
    std::unordered_map<std::string, std::shared_ptr<solis::Element>>                         named_elems;
    std::vector<std::pair<std::shared_ptr<solis::Element>, std::shared_ptr<solis::Element>>> links;

    std::shared_ptr<solis::Element> prev_elem    = nullptr;
    std::shared_ptr<solis::Element> current_elem = nullptr;
    bool                            pending_link = false;

    for (int i = 1; i < argc; ++i) {
        std::string token = argv[i];
        if (token == "!") {
            if (!current_elem) {
                std::cerr << "Syntax error near '!'\n";
                return 1;
            }
            prev_elem    = current_elem;
            current_elem = nullptr;
            pending_link = true;
            continue;
        }

        // Branch reference (e.g., "t.")
        if (!pending_link && token.size() > 1 && token.back() == '.') {
            std::string ref_name = token.substr(0, token.size() - 1);
            auto        it       = named_elems.find(ref_name);
            if (it == named_elems.end()) {
                std::cerr << "Error: Unknown element reference '" << ref_name << "'\n";
                return 1;
            }
            current_elem = it->second;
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
            pipeline.push_back(current_elem);

            if (pending_link && prev_elem) {
                links.emplace_back(prev_elem, current_elem);
                pending_link = false;
            }
        } else {
            // key=value for present element.
            if (!current_elem) {
                std::cerr << "Property '" << token << "' specified before element\n";
                return 1;
            }
            std::string key = token.substr(0, eq_pos);
            std::string val = token.substr(eq_pos + 1);
            if (key == "name") {
                named_elems[val] = current_elem;
            }
            current_elem->set_property(key, val);
        }
    }

    if (pending_link) {
        std::cerr << "Syntax error: trailing '!'\n";
        return 1;
    }

    // 2. Link elements (supports both static pads and request pads like tee)
    for (auto& [src_elem, dst_elem] : links) {
        auto src_pad  = src_elem->request_src_pad();
        auto sink_pad = dst_elem->get_sink_pad();
        if (!src_pad || !sink_pad || !src_pad->link(sink_pad)) {
            std::cerr << "Failed to link " << src_elem->name() << " -> " << dst_elem->name() << " (Type mismatch)\n";
            return 1;
        }
    }

    // 3. Run pipeline.
    std::cout << "Setting pipeline to PLAYING... (Press Ctrl+C to stop)\n";
    for (auto it = pipeline.rbegin(); it != pipeline.rend(); ++it) {
        (*it)->set_state(solis::State::SOLIS_PLAYING);
    }

    while (!g_quit) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::cout << "\nStopping pipeline...\n";
    for (auto& elem : pipeline) {
        elem->set_state(solis::State::SOLIS_NULL);
    }
    return 0;
}
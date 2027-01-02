#include "core/pipeline.hpp"
#include "core/plugin_manager.hpp"
#include "core/result.hpp"
#include "dashboard_server.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {
std::atomic<bool> g_keep_running{true};

void signal_handler(int /*signum*/) { g_keep_running.store(false); }

void print_usage(const char* prog) {
    std::cout << "Usage:\n"
              << "  " << prog << " [--port <9001>] <pipeline-description>\n";
}
}  // namespace

int main(int argc, char** argv) {
    uint16_t    port = 9001;
    std::string launch_desc;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if ((arg == "-p" || arg == "--port") && i + 1 < argc) {
            port = static_cast<uint16_t>(std::stoi(argv[++i]));
        } else {
            if (!launch_desc.empty()) {
                launch_desc += " ";
            }
            launch_desc += arg;
        }
    }

    if (launch_desc.empty()) {
        print_usage(argv[0]);
        return 1;
    }

    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    solis::PluginManager::instance().load_default_paths();

    std::string parse_err;
    auto        pipe = solis::Pipeline::parse_launch(launch_desc, &parse_err, false);
    if (!pipe) {
        std::cerr << "[solis-dashboard] Pipeline parse failed: " << parse_err << '\n';
        return 1;
    }

    solis::web::DashboardServer server(pipe, port);
    if (!solis::report(server.start(), "start dashboard server")) {
        return 1;
    }

    // Transition pipeline to PLAYING (errors are automatically captured & broadcast over WebSocket)
    (void)solis::report(pipe->set_state(solis::State::SOLIS_PLAYING), "pipeline PLAYING");

    while (g_keep_running.load()) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    server.stop();
    (void)pipe->set_state(solis::State::SOLIS_NULL);
    return 0;
}

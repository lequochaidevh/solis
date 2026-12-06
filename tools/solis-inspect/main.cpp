#include "include/core/plugin_manager.hpp"
#include <iostream>
#include <iomanip>

int main(int argc, char** argv) {
    auto& pm = solis::PluginManager::instance();
    if (argc > 1)
        pm.scan_directory(argv[1]);
    else
        pm.load_default_paths();

    const auto& plugins = pm.loaded_plugins();
    std::cout << "Found " << plugins.size() << " SOLIS plugin(s):\n\n";

    for (const auto& [name, plugin] : plugins) {
        std::cout << "  " << std::left << std::setw(18) << name << " v" << std::setw(8) << plugin->metadata.version
                  << " - " << plugin->metadata.description << "\n";
    }
    return 0;
}

#include "codegen.hpp"
#include "plugin_manager.hpp"

#include <iomanip>
#include <iostream>
#include <string>

using solis::AnsiColors;

namespace {

void print_usage(const char* prog_name) {
    std::cout << "Usage:\n"
              << "  " << prog_name << " [-d <plugin-dir>]                       List all available plugins\n"
              << "  " << prog_name << " [-d <plugin-dir>] <plugin-name>         Show detailed plugin metadata\n"
              << "  " << prog_name << " [-d <plugin-dir>] --codegen -o <file>   Generate typed C++17 wrapper header\n";
}

void print_plugin_list(const solis::PluginManager& pm, const AnsiColors& c) {
    const auto& plugins = pm.loaded_plugins();
    std::cout << c.bold << "Found " << c.cyan << plugins.size() << c.reset << c.bold << " SOLIS plugin(s):\n\n"
              << c.reset;

    for (const auto& [name, plugin] : plugins) {
        std::cout << "  " << c.bold << c.green << std::left << std::setw(18) << name << c.reset << " " << c.yellow
                  << "v" << std::setw(8) << plugin->metadata.version << c.reset << " - " << plugin->metadata.description
                  << "\n";
    }
}

int print_plugin_details(const solis::PluginManager& pm, const std::string& target_name, const AnsiColors& c) {
    const auto& plugins = pm.loaded_plugins();
    auto        it      = plugins.find(target_name);
    if (it == plugins.end()) {
        std::cerr << "Error: Plugin '" << target_name << "' not found.\n";
        return 1;
    }

    const auto& plugin = it->second;
    const auto& meta   = plugin->metadata;

    std::cout << c.bold << c.cyan << "Plugin Details:\n"
              << c.reset << "  " << c.bold << "Name         : " << c.reset << c.green
              << (meta.name ? meta.name : target_name.c_str()) << c.reset << "\n"
              << "  " << c.bold << "Filename     : " << c.reset << c.dim
              << (plugin->so_path.empty() ? "N/A" : plugin->so_path) << c.reset << "\n"
              << "  " << c.bold << "Version      : " << c.reset << c.yellow << (meta.version ? meta.version : "0.0.0")
              << c.reset << "\n"
              << "  " << c.bold << "Description  : " << c.reset << (meta.description ? meta.description : "N/A") << "\n"
              << "  " << c.bold << "Author       : " << c.reset << (meta.author ? meta.author : "Unknown") << "\n"
              << "  " << c.bold << "API Version  : " << c.reset << meta.api_version << "\n";

    std::cout << "\n" << c.bold << c.cyan << "Properties (" << meta.property_count << "):\n" << c.reset;
    if (!meta.properties || meta.property_count == 0) {
        std::cout << "  " << c.dim << "None documented\n" << c.reset;
    } else {
        for (size_t i = 0; i < meta.property_count; ++i) {
            const auto& prop = meta.properties[i];
            std::cout << "  " << c.bold << c.green << std::left << std::setw(18) << (prop.name ? prop.name : "")
                      << c.reset << " " << c.dim << "(" << c.reset << c.magenta
                      << (prop.type_name ? prop.type_name : "any") << c.reset << c.dim << ", default: " << c.reset
                      << c.yellow << (prop.default_value ? prop.default_value : "") << c.reset << c.dim << ")\n"
                      << c.reset << "      " << (prop.description ? prop.description : "") << "\n";
        }
    }

    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string plugin_dir;
    std::string target_plugin;
    std::string codegen_output;
    bool        codegen_mode = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help") {
            print_usage(argv[0]);
            return 0;
        } else if ((arg == "-d" || arg == "--plugin-dir") && i + 1 < argc) {
            plugin_dir = argv[++i];
        } else if (arg == "--codegen") {
            codegen_mode = true;
        } else if ((arg == "-o" || arg == "--output") && i + 1 < argc) {
            codegen_output = argv[++i];
        } else {
            target_plugin = std::move(arg);
        }
    }

    auto& pm = solis::PluginManager::instance();
    if (!plugin_dir.empty()) {
        pm.scan_directory(plugin_dir);
    } else {
        pm.load_default_paths();
    }

    if (codegen_mode) {
        if (codegen_output.empty()) {
            std::cerr << "Error: --codegen requires -o <output.hpp>.\n";
            return 1;
        }
        return solis::tools::generate_cpp_wrappers(pm, codegen_output);
    }

    const auto& colors = solis::LogConfig::instance().colors();
    if (target_plugin.empty()) {
        print_plugin_list(pm, colors);
        return 0;
    }

    return print_plugin_details(pm, target_plugin, colors);
}
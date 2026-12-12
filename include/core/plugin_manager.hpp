#pragma once
#include "plugin/plugin_abi.hpp"
#include <dlfcn.h>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>

namespace solis {

class PluginManager {
 public:
    struct LoadedPlugin {
        void*                 handle{nullptr};
        std::string           so_path;
        SolisPluginMetadata   metadata{};
        SolisCreateElementFn  create_fn{nullptr};
        SolisDestroyElementFn destroy_fn{nullptr};
        ~LoadedPlugin();
    };
    using PluginList = std::unordered_map<std::string, std::shared_ptr<LoadedPlugin>>;

    static PluginManager& instance();
    size_t                scan_directory(const std::string& dir_path);  // Scan directory and load all valid .so files
    size_t                load_default_paths();
    bool load_plugin(const std::string& so_path);  // Factory create Element from plugin name (Ex: "consolesink")
    std::shared_ptr<Element> create_element(const std::string& plugin_name, const std::string& instance_name = "");
    const PluginList&        loaded_plugins() const;

 private:
    PluginManager() = default;
    PluginList _plugins;
};

}  // namespace solis
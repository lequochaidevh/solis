#pragma once
#include "plugin/plugin_abi.hpp"
#include <dlfcn.h>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>

namespace solis {

struct LoadedPlugin {
    void*                 handle{nullptr};
    SolisPluginMetadata   metadata{};
    SolisCreateElementFn  create_fn{nullptr};
    SolisDestroyElementFn destroy_fn{nullptr};

    ~LoadedPlugin() {
        if (handle) {
            dlclose(handle);
        }
    }
};

class PluginManager {
 public:
    static PluginManager& instance() {
        static PluginManager inst;
        return inst;
    }

    // Scan directory and load all valid .so files
    size_t scan_directory(const std::string& dir_path) {
        namespace fs = std::filesystem;
        if (!fs::exists(dir_path) || !fs::is_directory(dir_path)) return 0;

        size_t loaded_count = 0;
        for (const auto& entry : fs::directory_iterator(dir_path)) {
            if (entry.path().extension() == ".so") {
                if (load_plugin(entry.path().string())) {
                    ++loaded_count;
                }
            }
        }
        return loaded_count;
    }

    size_t load_default_paths() {
        size_t total = 0;
        if (const char* env_paths = std::getenv("SOLIS_PLUGIN_PATH")) {
            std::string paths(env_paths);
            size_t      start = 0, end = 0;
            while ((end = paths.find(':', start)) != std::string::npos) {
                total += scan_directory(paths.substr(start, end - start));
                start = end + 1;
            }
            total += scan_directory(paths.substr(start));
        } else {
            total += scan_directory("./build/plugins");
        }
        return total;
    }

    bool load_plugin(const std::string& so_path) {
        // Load with RTLD_LOCAL to prevent symbol collisions across plugins.
        void* handle = dlopen(so_path.c_str(), RTLD_NOW | RTLD_LOCAL);
        if (!handle) {
            std::cerr << "[PluginManager] dlopen failed (" << so_path << "): " << dlerror() << "\n";
            return false;
        }

        auto get_meta   = reinterpret_cast<SolisGetMetadataFn>(dlsym(handle, "solis_plugin_get_metadata"));
        auto create_fn  = reinterpret_cast<SolisCreateElementFn>(dlsym(handle, "solis_plugin_create"));
        auto destroy_fn = reinterpret_cast<SolisDestroyElementFn>(dlsym(handle, "solis_plugin_destroy"));

        if (!get_meta || !create_fn || !destroy_fn) {
            dlclose(handle);
            return false;
        }

        const SolisPluginMetadata* meta = get_meta();
        if ((meta->api_version >> 8) != (SOLIS_PLUGIN_API_VERSION >> 8)) {
            std::cerr << "[PluginManager] ABI mismatch in " << so_path << "\n";
            dlclose(handle);
            return false;
        }

        auto plugin        = std::make_shared<LoadedPlugin>();
        plugin->handle     = handle;
        plugin->metadata   = *meta;
        plugin->create_fn  = create_fn;
        plugin->destroy_fn = destroy_fn;

        _plugins[meta->name] = std::move(plugin);
        return true;
    }

    // Factory create Element from plugin name (Ex: "console-sink")
    std::shared_ptr<Element> create_element(const std::string& plugin_name, const std::string& instance_name = "") {
        auto it = _plugins.find(plugin_name);
        if (it == _plugins.end()) return nullptr;

        auto     plugin  = it->second;
        Element* raw_ptr = plugin->create_fn(instance_name.empty() ? plugin_name.c_str() : instance_name.c_str());
        if (!raw_ptr) return nullptr;

        // Capture LoadedPlugin shared_ptr in deleter to ensure the .so is not closed before Element's destructor runs
        return std::shared_ptr<Element>(raw_ptr, [plugin](Element* p) { plugin->destroy_fn(p); });
    }

    const auto& loaded_plugins() const { return _plugins; }

 private:
    PluginManager() = default;
    std::unordered_map<std::string, std::shared_ptr<LoadedPlugin>> _plugins;
};

}  // namespace solis
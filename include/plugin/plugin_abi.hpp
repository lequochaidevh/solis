#pragma once
#include "core/element.hpp"
#include <memory>

#define SOLIS_MAKE_VERSION(major, minor, patch) \
    ((static_cast<uint32_t>(major) << 16) | (static_cast<uint32_t>(minor) << 8) | static_cast<uint32_t>(patch))

#define SOLIS_PLUGIN_API_VERSION     SOLIS_MAKE_VERSION(0, 0, 1)  // Value = 0x00000001
#define SOLIS_PLUGIN_API_VERSION_STR "0.0.1"

extern "C" {

// Pure C metadata allowing solis-inspect to read without instantiating Element
struct SolisPluginMetadata {
    uint32_t    api_version;
    const char* name;
    const char* version;
    const char* description;
    const char* author;
};

// Function pointer to the factory method that instantiates an Element.
using SolisCreateElementFn  = solis::Element* (*)(const char* instance_name);
using SolisDestroyElementFn = void (*)(solis::Element* instance);
using SolisGetMetadataFn    = const SolisPluginMetadata* (*)();

}  // extern "C"

#define SOLIS_DEFINE_PLUGIN(ClassType, PluginName, Version, Desc, Author)                                           \
    extern "C" {                                                                                                    \
    __attribute__((visibility("default"))) const SolisPluginMetadata* solis_plugin_get_metadata() {                 \
        static const SolisPluginMetadata meta{SOLIS_PLUGIN_API_VERSION, PluginName, Version, Desc, Author};         \
        return &meta;                                                                                               \
    }                                                                                                               \
    __attribute__((visibility("default"))) solis::Element* solis_plugin_create(const char* instance_name) {         \
        return new ClassType(instance_name ? instance_name : PluginName);                                           \
    }                                                                                                               \
    __attribute__((visibility("default"))) void solis_plugin_destroy(solis::Element* instance) { delete instance; } \
    }

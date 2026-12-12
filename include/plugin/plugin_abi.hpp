#pragma once
#include "core/element.hpp"
#include <memory>

#define SOLIS_MAKE_VERSION(major, minor, patch) \
    ((static_cast<uint32_t>(major) << 16) | (static_cast<uint32_t>(minor) << 8) | static_cast<uint32_t>(patch))

#define SOLIS_PLUGIN_API_VERSION     SOLIS_MAKE_VERSION(0, 0, 1)  // Value = 0x00000001
#define SOLIS_PLUGIN_API_VERSION_STR "0.0.1"

extern "C" {

// Pure C property descriptor for solis-inspect and runtime introspection
struct SolisPropertyMetadata {
    const char* name;
    const char* type_name;      // e.g., "int", "uint64", "string", "bool"
    const char* default_value;  // e.g., "0", "\"\"", "false"
    const char* description;
};

// Pure C metadata allowing solis-inspect to read without instantiating Element
struct SolisPluginMetadata {
    uint32_t                     api_version;
    const char*                  name;
    const char*                  version;
    const char*                  description;
    const char*                  author;
    const SolisPropertyMetadata* properties;
    size_t                       property_count;
};

// Function pointers for plugin lifecycle and metadata retrieval
using SolisCreateElementFn  = solis::Element* (*)(const char* instance_name);
using SolisDestroyElementFn = void (*)(solis::Element* instance);
using SolisGetMetadataFn    = const SolisPluginMetadata* (*)();

}  // extern "C"

// Register a plugin with NO documented properties
#define SOLIS_DEFINE_PLUGIN(ClassType, PluginName, Version, Desc, Author)                                           \
    extern "C" {                                                                                                    \
    __attribute__((visibility("default"))) const SolisPluginMetadata* solis_plugin_get_metadata() {                 \
        static const SolisPluginMetadata meta{                                                                      \
            SOLIS_PLUGIN_API_VERSION, PluginName, Version, Desc, Author, nullptr, 0};                               \
        return &meta;                                                                                               \
    }                                                                                                               \
    __attribute__((visibility("default"))) solis::Element* solis_plugin_create(const char* instance_name) {         \
        return new ClassType(instance_name ? instance_name : PluginName);                                           \
    }                                                                                                               \
    __attribute__((visibility("default"))) void solis_plugin_destroy(solis::Element* instance) { delete instance; } \
    }

// Helper entry macro for property lists
#define SOLIS_PROPERTY(Name, TypeName, DefaultVal, Desc) \
    SolisPropertyMetadata { Name, TypeName, DefaultVal, Desc }

// Register a plugin WITH documented properties (zero Element instantiation required)
#define SOLIS_DEFINE_PLUGIN_WITH_PROPS(ClassType, PluginName, Version, Desc, Author, ...)                            \
    extern "C" {                                                                                                     \
    __attribute__((visibility("default"))) const SolisPluginMetadata* solis_plugin_get_metadata() {                  \
        static const SolisPropertyMetadata props[] = {__VA_ARGS__};                                                  \
        static const SolisPluginMetadata   meta{                                                                     \
            SOLIS_PLUGIN_API_VERSION, PluginName, Version, Desc, Author, props, sizeof(props) / sizeof(props[0])}; \
        return &meta;                                                                                                \
    }                                                                                                                \
    __attribute__((visibility("default"))) solis::Element* solis_plugin_create(const char* instance_name) {          \
        return new ClassType(instance_name ? instance_name : PluginName);                                            \
    }                                                                                                                \
    __attribute__((visibility("default"))) void solis_plugin_destroy(solis::Element* instance) { delete instance; }  \
    }

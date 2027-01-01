#include "plugin_manager.hpp"
#include "pipeline_launch_constexpr.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

using namespace solis;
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

// Converts kebab-case / snake_case identifiers into snake_case C++ method names
std::string to_snake_case(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for (char ch : raw) {
        if (std::isalnum(static_cast<unsigned char>(ch))) {
            out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
        } else if (out.empty() || out.back() != '_') {
            out.push_back('_');
        }
    }
    if (!out.empty() && std::isdigit(static_cast<unsigned char>(out.front()))) {
        out.insert(out.begin(), '_');
    }
    return out;
}

// Converts kebab-case / snake_case identifiers into PascalCase C++ class/enum names
std::string to_pascal_case(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    bool capitalize = true;
    for (char ch : raw) {
        if (std::isalnum(static_cast<unsigned char>(ch))) {
            if (capitalize) {
                out.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
                capitalize = false;
            } else {
                out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
            }
        } else {
            capitalize = true;
        }
    }
    if (out.empty() || std::isdigit(static_cast<unsigned char>(out.front()))) {
        out.insert(out.begin(), 'E');
    }
    return out;
}

std::vector<std::string> split_enum_choices(std::string_view type_str) {
    if (type_str.rfind("enum:", 0) == 0) {
        type_str.remove_prefix(5);
    }
    std::vector<std::string> choices;
    std::size_t              start = 0;
    while (start <= type_str.size()) {
        const std::size_t pos   = type_str.find('|', start);
        const std::size_t len   = (pos == std::string_view::npos) ? (type_str.size() - start) : (pos - start);
        std::string_view  token = type_str.substr(start, len);
        if (!token.empty()) {
            choices.emplace_back(token);
        }
        if (pos == std::string_view::npos) {
            break;
        }
        start = pos + 1;
    }
    return choices;
}

int generate_cpp_wrappers(const solis::PluginManager& pm, const std::string& output_path) {
    namespace fs = std::filesystem;

    std::error_code ec;
    const fs::path  out_file(output_path);
    if (out_file.has_parent_path()) {
        fs::create_directories(out_file.parent_path(), ec);
    }

    std::ofstream out(output_path, std::ios::binary | std::ios::trunc);
    if (!out.is_open()) {
        std::cerr << "Error: Failed to open output header '" << output_path << "' for writing.\n";
        return 1;
    }

    out << "// AUTO-GENERATED BY solis-inspect --codegen. DO NOT EDIT MANUALLY.\n"
        << "#pragma once\n\n"
        << "#include \"core/element.hpp\"\n"
        << "#include \"core/pipeline.hpp\"\n"
        << "#include \"core/plugin_manager.hpp\"\n"
        << "#include \"core/result.hpp\"\n\n"
        << "#include <cstdint>\n"
        << "#include <memory>\n"
        << "#include <string>\n"
        << "#include <string_view>\n"
        << "#include <utility>\n\n"
        << "namespace solis::gen {\n\n"
        << "class TypedElement {\n"
        << " public:\n"
        << "    explicit TypedElement(std::shared_ptr<Element> elem) noexcept : _elem(std::move(elem)) {}\n\n"
        << "    bool valid() const noexcept { return _elem != nullptr; }\n"
        << "    explicit operator bool() const noexcept { return valid(); }\n"
        << "    const std::shared_ptr<Element>& raw() const noexcept { return _elem; }\n\n"
        << "    [[nodiscard]] Result set_state(State new_state) {\n"
        << "        return _elem ? _elem->set_state(new_state) : Result::ElementNotFound;\n"
        << "    }\n\n"
        << "    [[nodiscard]] Result link_to(TypedElement& next,\n"
        << "                                 const std::string& src_name = \"src\",\n"
        << "                                 const std::string& sink_name = \"sink\") {\n"
        << "        if (!_elem || !next._elem) return Result::ElementNotFound;\n"
        << "        return _elem->link_to(*next._elem, src_name, sink_name);\n"
        << "    }\n\n"
        << " protected:\n"
        << "    std::shared_ptr<Element> _elem;\n"
        << "};\n\n";

    std::vector<std::string> sorted_names;
    sorted_names.reserve(pm.loaded_plugins().size());
    for (const auto& [name, _] : pm.loaded_plugins()) {
        sorted_names.push_back(name);
    }
    std::sort(sorted_names.begin(), sorted_names.end());

    for (const auto& plugin_name : sorted_names) {
        const auto&       plugin = pm.loaded_plugins().at(plugin_name);
        const auto&       meta   = plugin->metadata;
        const std::string cls    = to_pascal_case(plugin_name);

        out << "// Plugin: " << plugin_name << " (v" << (meta.version ? meta.version : "0.0.0") << ")\n"
            << "class " << cls << " final : public TypedElement {\n"
            << " public:\n"
            << "    static constexpr std::string_view kPluginName = \"" << plugin_name << "\";\n"
            << "    using TypedElement::TypedElement;\n\n"
            << "    static " << cls << " create(const std::string& instance_name = \"\") {\n"
            << "        return " << cls
            << "(PluginManager::instance().create_element(std::string(kPluginName), instance_name));\n"
            << "    }\n\n"
            << "    static " << cls << " from(const Pipeline& pipe, const std::string& instance_name) {\n"
            << "        return " << cls << "(pipe.get_element_by_name(instance_name));\n"
            << "    }\n";

        if (meta.properties && meta.property_count > 0) {
            for (std::size_t i = 0; i < meta.property_count; ++i) {
                const auto& prop = meta.properties[i];
                if (!prop.name) {
                    continue;
                }

                const std::string_view prop_name(prop.name);
                const std::string_view type_name(prop.type_name ? prop.type_name : "string");
                const std::string      method_name = "set_" + to_snake_case(prop_name);

                out << "\n";
                if (prop.description && prop.description[0] != '\0') {
                    out << "    // " << prop.description << '\n';
                }

                if (type_name.rfind("enum:", 0) == 0 || type_name.find('|') != std::string_view::npos) {
                    const auto        choices   = split_enum_choices(type_name);
                    const std::string enum_name = to_pascal_case(prop_name);

                    out << "    enum class " << enum_name << " {\n";
                    for (std::size_t c = 0; c < choices.size(); ++c) {
                        out << "        " << to_pascal_case(choices[c]) << (c + 1 < choices.size() ? "," : "") << "\n";
                    }
                    out << "    };\n\n";

                    out << "    [[nodiscard]] Result " << method_name << "(" << enum_name << " val) {\n"
                        << "        if (!_elem) return Result::ElementNotFound;\n"
                        << "        switch (val) {\n";
                    for (const auto& choice : choices) {
                        out << "            case " << enum_name << "::" << to_pascal_case(choice)
                            << ": return _elem->set_property(\"" << prop_name << "\", \"" << choice << "\");\n";
                    }
                    out << "        }\n"
                        << "        return Result::InvalidValue;\n"
                        << "    }\n";
                } else if (type_name == "int" || type_name == "int32" || type_name == "int64") {
                    out << "    [[nodiscard]] Result " << method_name << "(int64_t val) {\n"
                        << "        return _elem ? _elem->set_property(\"" << prop_name << "\", std::to_string(val))\n"
                        << "                     : Result::ElementNotFound;\n"
                        << "    }\n";
                } else if (type_name == "uint" || type_name == "uint32" || type_name == "uint64" ||
                           type_name == "size") {
                    out << "    [[nodiscard]] Result " << method_name << "(uint64_t val) {\n"
                        << "        return _elem ? _elem->set_property(\"" << prop_name << "\", std::to_string(val))\n"
                        << "                     : Result::ElementNotFound;\n"
                        << "    }\n";
                } else if (type_name == "float" || type_name == "double") {
                    out << "    [[nodiscard]] Result " << method_name << "(double val) {\n"
                        << "        return _elem ? _elem->set_property(\"" << prop_name << "\", std::to_string(val))\n"
                        << "                     : Result::ElementNotFound;\n"
                        << "    }\n";
                } else if (type_name == "bool") {
                    out << "    [[nodiscard]] Result " << method_name << "(bool val) {\n"
                        << "        return _elem ? _elem->set_property(\"" << prop_name
                        << "\", val ? \"true\" : \"false\")\n"
                        << "                     : Result::ElementNotFound;\n"
                        << "    }\n";
                } else {
                    out << "    [[nodiscard]] Result " << method_name << "(std::string_view val) {\n"
                        << "        return _elem ? _elem->set_property(\"" << prop_name << "\", std::string(val))\n"
                        << "                     : Result::ElementNotFound;\n"
                        << "    }\n";
                }
            }
        }

        out << "};\n\n";
    }

    out << "}  // namespace solis::gen\n";
    out.flush();

    std::cout << "Generated typed C++ plugin wrappers for " << sorted_names.size() << " plugin(s) -> " << output_path
              << "\n";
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
        return generate_cpp_wrappers(pm, codegen_output);
    }

    const auto& cfg    = solis::LogConfig::instance();
    const auto& colors = cfg.colors();

    if (target_plugin.empty()) {
        print_plugin_list(pm, colors);
        return 0;
    }

    return print_plugin_details(pm, target_plugin, colors);
}

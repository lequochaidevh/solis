#pragma once

#include "plugin_manager.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace solis::tools {

namespace detail {

    inline std::string to_snake_case(std::string_view raw) {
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

    inline std::string to_pascal_case(std::string_view raw) {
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

    inline std::vector<std::string> split_enum_choices(std::string_view type_str) {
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

    inline void write_property_method(std::ostream& out, const SolisPropertyMetadata& prop) {
        if (!prop.name) {
            return;
        }

        const std::string_view prop_name(prop.name);
        const std::string_view type_name(prop.type_name ? prop.type_name : "string");
        const std::string      method_name = "set_" + to_snake_case(prop_name);

        out << '\n';
        if (prop.description && prop.description[0] != '\0') {
            out << "    // " << prop.description << '\n';
        }

        if (type_name.rfind("enum:", 0) == 0 || type_name.find('|') != std::string_view::npos) {
            const auto        choices   = split_enum_choices(type_name);
            const std::string enum_name = to_pascal_case(prop_name);

            out << "    enum class " << enum_name << " {\n";
            for (std::size_t c = 0; c < choices.size(); ++c) {
                out << "        " << to_pascal_case(choices[c]) << (c + 1 < choices.size() ? "," : "") << '\n';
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
        } else if (type_name == "uint" || type_name == "uint32" || type_name == "uint64" || type_name == "size") {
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
                << "        return _elem ? _elem->set_property(\"" << prop_name << "\", val ? \"true\" : \"false\")\n"
                << "                     : Result::ElementNotFound;\n"
                << "    }\n";
        } else {
            out << "    [[nodiscard]] Result " << method_name << "(std::string_view val) {\n"
                << "        return _elem ? _elem->set_property(\"" << prop_name << "\", std::string(val))\n"
                << "                     : Result::ElementNotFound;\n"
                << "    }\n";
        }
    }

}  // namespace detail

inline int generate_cpp_wrappers(const solis::PluginManager& pm, const std::string& output_path) {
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

    out << "// AUTO-GENERATED BY solis-generate --codegen. DO NOT EDIT MANUALLY.\n"
        << "#pragma once\n\n"
        << "#include \"core/pipeline_launch_constexpr.hpp\"\n\n"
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

    // 1. Emit typed C++ wrapper class per plugin
    for (const auto& plugin_name : sorted_names) {
        const auto&       plugin = pm.loaded_plugins().at(plugin_name);
        const auto&       meta   = plugin->metadata;
        const std::string cls    = detail::to_pascal_case(plugin_name);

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
                detail::write_property_method(out, meta.properties[i]);
            }
        }
        out << "};\n\n";
    }

    // 2. Emit compile-time schema table & constexpr compile_launch() entrypoint
    out << "inline constexpr std::array<PluginMetaSpec, " << sorted_names.size() << "> kGeneratedPluginSpecs = {{\n";
    for (const auto& plugin_name : sorted_names) {
        const auto& plugin = pm.loaded_plugins().at(plugin_name);
        const auto& meta   = plugin->metadata;
        out << "    PluginMetaSpec{\"" << plugin_name << "\", {{";
        std::size_t count = 0;
        if (meta.properties && meta.property_count > 0) {
            for (std::size_t i = 0; i < meta.property_count && count < 24; ++i) {
                const auto& prop = meta.properties[i];
                if (!prop.name) continue;
                out << (count > 0 ? ", " : " ") << "PropMetaSpec{\"" << prop.name << "\", \""
                    << (prop.type_name ? prop.type_name : "string") << "\"}";
                ++count;
            }
        }
        out << " }}, " << count << "},\n";
    }

    out << "}};\n\n"
        << "template <std::size_t MaxElems = 24, std::size_t MaxLinks = 32>\n"
        << "constexpr LaunchBlueprint<MaxElems, MaxLinks> compile_launch(std::string_view desc) noexcept {\n"
        << "    return validate_launch_with_specs<MaxElems, MaxLinks>(desc, kGeneratedPluginSpecs);\n"
        << "}\n\n"
        << "}  // namespace solis::gen\n";
    out.flush();

    std::cout << "Generated typed C++ plugin wrappers for " << sorted_names.size() << " plugin(s) -> " << output_path
              << '\n';
    return 0;
}

}  // namespace solis::tools

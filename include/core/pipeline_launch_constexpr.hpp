#pragma once

#include "core/element.hpp"
#include "core/pipeline.hpp"
#include "core/plugin_manager.hpp"
#include "core/result.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>

namespace solis::gen {

struct PropMetaSpec {
    std::string_view name;
    std::string_view type_name;  // "int", "uint64", "bool", "double", "string", "enum:a|b|c"
};

struct PluginMetaSpec {
    std::string_view             plugin_name;
    std::array<PropMetaSpec, 24> props{};
    std::size_t                  prop_count = 0;
};

struct LaunchProp {
    std::string_view key;
    std::string_view value;
};

struct LaunchElement {
    std::string_view           type;
    std::string_view           alias;
    std::array<LaunchProp, 24> properties{};
    std::size_t                prop_count = 0;
};

struct LaunchLink {
    std::size_t      src_idx = 0;
    std::string_view src_pad;
    std::size_t      dst_idx = 0;
    std::string_view dst_pad;
};

template <std::size_t MaxElems = 24, std::size_t MaxLinks = 32>
struct LaunchBlueprint {
    bool                                valid = false;
    std::string_view                    error_msg;
    std::array<LaunchElement, MaxElems> elements{};
    std::size_t                         elem_count = 0;
    std::array<LaunchLink, MaxLinks>    links{};
    std::size_t                         link_count = 0;
};

namespace detail {

    constexpr bool is_ws(char c) noexcept { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

    constexpr std::size_t find_char(std::string_view sv, char target) noexcept {
        for (std::size_t i = 0; i < sv.size(); ++i) {
            if (sv[i] == target) return i;
        }
        return std::string_view::npos;
    }

    constexpr bool starts_with(std::string_view sv, std::string_view prefix) noexcept {
        if (sv.size() < prefix.size()) return false;
        for (std::size_t i = 0; i < prefix.size(); ++i) {
            if (sv[i] != prefix[i]) return false;
        }
        return true;
    }

    constexpr bool validate_signed_int(std::string_view val) noexcept {
        if (val.empty()) return false;
        std::size_t i = (val[0] == '-' || val[0] == '+') ? 1 : 0;
        if (i >= val.size()) return false;
        for (; i < val.size(); ++i) {
            if (val[i] < '0' || val[i] > '9') return false;
        }
        return true;
    }

    constexpr bool validate_unsigned_int(std::string_view val) noexcept {
        if (val.empty()) return false;
        for (char c : val) {
            if (c < '0' || c > '9') return false;
        }
        return true;
    }

    constexpr bool validate_float(std::string_view val) noexcept {
        if (val.empty()) return false;
        std::size_t i = (val[0] == '-' || val[0] == '+') ? 1 : 0;
        if (i >= val.size()) return false;
        bool has_digit = false;
        bool has_dot   = false;
        for (; i < val.size(); ++i) {
            if (val[i] >= '0' && val[i] <= '9') {
                has_digit = true;
            } else if (val[i] == '.' && !has_dot) {
                has_dot = true;
            } else {
                return false;
            }
        }
        return has_digit;
    }

    constexpr bool validate_bool(std::string_view val) noexcept {
        return val == "true" || val == "false" || val == "1" || val == "0";
    }

    constexpr bool validate_enum(std::string_view choices_str, std::string_view val) noexcept {
        if (starts_with(choices_str, "enum:")) {
            choices_str.remove_prefix(5);
        }
        std::size_t start = 0;
        while (start <= choices_str.size()) {
            const std::size_t pos   = find_char(choices_str.substr(start), '|');
            const std::size_t len   = (pos == std::string_view::npos) ? (choices_str.size() - start) : pos;
            const auto        token = choices_str.substr(start, len);
            if (!token.empty() && token == val) {
                return true;
            }
            if (pos == std::string_view::npos) break;
            start += pos + 1;
        }
        return false;
    }

    constexpr bool validate_prop_type(std::string_view type_name, std::string_view val) noexcept {
        if (starts_with(type_name, "enum:") || find_char(type_name, '|') != std::string_view::npos) {
            return validate_enum(type_name, val);
        }
        if (type_name == "int" || type_name == "int32" || type_name == "int64") {
            return validate_signed_int(val);
        }
        if (type_name == "uint" || type_name == "uint32" || type_name == "uint64" || type_name == "size") {
            return validate_unsigned_int(val);
        }
        if (type_name == "float" || type_name == "double") {
            return validate_float(val);
        }
        if (type_name == "bool") {
            return validate_bool(val);
        }
        return true;  // "string", "json", "path", etc.
    }

    template <std::size_t N>
    constexpr const PluginMetaSpec* find_plugin_spec(const std::array<PluginMetaSpec, N>& specs,
                                                     std::string_view                     plugin_name) noexcept {
        for (std::size_t i = 0; i < N; ++i) {
            if (specs[i].plugin_name == plugin_name) {
                return &specs[i];
            }
        }
        return nullptr;
    }

    constexpr const PropMetaSpec* find_prop_spec(const PluginMetaSpec& plugin, std::string_view key) noexcept {
        for (std::size_t i = 0; i < plugin.prop_count; ++i) {
            if (plugin.props[i].name == key) {
                return &plugin.props[i];
            }
        }
        return nullptr;
    }

}  // namespace detail

// Compile-time syntax, plugin, property key, and property value validator
template <std::size_t MaxElems = 24, std::size_t MaxLinks = 32, std::size_t NumPlugins = 0>
constexpr LaunchBlueprint<MaxElems, MaxLinks> validate_launch_with_specs(
    std::string_view desc, const std::array<PluginMetaSpec, NumPlugins>& specs) noexcept {
    LaunchBlueprint<MaxElems, MaxLinks> bp{};

    int              prev_idx     = -1;
    int              curr_idx     = -1;
    std::string_view prev_src_pad = "";
    bool             pending_link = false;

    std::size_t pos = 0;
    while (pos < desc.size()) {
        while (pos < desc.size() && detail::is_ws(desc[pos])) {
            ++pos;
        }
        if (pos >= desc.size()) break;

        // Scan next token (supports double-quoted substrings like message="HELLO SOLIS")
        const std::size_t tok_start = pos;
        bool              in_quotes = false;
        while (pos < desc.size()) {
            const char c = desc[pos];
            if (c == '"') {
                in_quotes = !in_quotes;
                ++pos;
            } else if (!in_quotes && detail::is_ws(c)) {
                break;
            } else {
                ++pos;
            }
        }
        if (in_quotes) {
            bp.error_msg = "Unterminated quote in launch description";
            return bp;
        }

        const std::string_view token = desc.substr(tok_start, pos - tok_start);

        // Case 1: Link operator '!'
        if (token == "!") {
            if (curr_idx < 0 || pending_link) {
                bp.error_msg = "Syntax error near '!'";
                return bp;
            }
            prev_idx     = curr_idx;
            curr_idx     = -1;
            pending_link = true;
            continue;
        }

        const std::size_t eq_pos  = detail::find_char(token, '=');
        const std::size_t dot_pos = detail::find_char(token, '.');

        // Case 2: Pad / Branch reference '<alias>.' or '<alias>.<pad_name>'
        if (dot_pos != std::string_view::npos && dot_pos > 0 && eq_pos == std::string_view::npos) {
            const std::string_view ref = token.substr(0, dot_pos);
            const std::string_view pad = token.substr(dot_pos + 1);

            int found_idx = -1;
            for (std::size_t i = 0; i < bp.elem_count; ++i) {
                if (bp.elements[i].alias == ref) {
                    found_idx = static_cast<int>(i);
                    break;
                }
            }
            if (found_idx < 0) {
                bp.error_msg = "Unknown element alias reference";
                return bp;
            }

            if (pending_link) {
                if (prev_idx < 0 || bp.link_count >= MaxLinks) {
                    bp.error_msg = "Invalid or overflowing link before pad reference";
                    return bp;
                }
                bp.links[bp.link_count++] = LaunchLink{static_cast<std::size_t>(prev_idx), prev_src_pad,
                                                       static_cast<std::size_t>(found_idx), pad};
                prev_src_pad              = "";
                pending_link              = false;
            } else {
                prev_src_pad = pad;
            }
            curr_idx = found_idx;
            continue;
        }

        // Case 3: Property 'key=value'
        if (eq_pos != std::string_view::npos) {
            if (curr_idx < 0) {
                bp.error_msg = "Property specified before element";
                return bp;
            }
            const std::string_view key = token.substr(0, eq_pos);
            std::string_view       val = token.substr(eq_pos + 1);
            if (val.size() >= 2 && val.front() == '"' && val.back() == '"') {
                val = val.substr(1, val.size() - 2);
            }

            auto& elem = bp.elements[static_cast<std::size_t>(curr_idx)];
            if (key == "name") {
                if (val.empty()) {
                    bp.error_msg = "Empty element name";
                    return bp;
                }
                elem.alias = val;
            } else {
                const auto* plugin_spec = detail::find_plugin_spec(specs, elem.type);
                if (!plugin_spec) {
                    bp.error_msg = "Unknown plugin type";
                    return bp;
                }
                const auto* prop_spec = detail::find_prop_spec(*plugin_spec, key);
                if (!prop_spec) {
                    bp.error_msg = "Unknown property key for plugin";
                    return bp;
                }
                if (!detail::validate_prop_type(prop_spec->type_name, val)) {
                    bp.error_msg = "Invalid property value type";
                    return bp;
                }
                if (elem.prop_count >= 24) {
                    bp.error_msg = "Too many properties on element";
                    return bp;
                }
                elem.properties[elem.prop_count++] = LaunchProp{key, val};
            }
            continue;
        }

        // Case 4: New element type name
        if (!detail::find_plugin_spec(specs, token)) {
            bp.error_msg = "Unknown plugin type";
            return bp;
        }
        if (bp.elem_count >= MaxElems) {
            bp.error_msg = "Too many elements in launch pipeline";
            return bp;
        }

        curr_idx                     = static_cast<int>(bp.elem_count);
        bp.elements[bp.elem_count++] = LaunchElement{token, "", {}, 0};

        if (pending_link && prev_idx >= 0) {
            if (bp.link_count >= MaxLinks) {
                bp.error_msg = "Too many links in launch pipeline";
                return bp;
            }
            bp.links[bp.link_count++] =
                LaunchLink{static_cast<std::size_t>(prev_idx), prev_src_pad, static_cast<std::size_t>(curr_idx), ""};
            prev_src_pad = "";
            pending_link = false;
        }
    }

    if (bp.elem_count == 0) {
        bp.error_msg = "Empty pipeline description";
        return bp;
    }
    if (pending_link) {
        bp.error_msg = "Trailing '!' in launch description";
        return bp;
    }

    bp.valid = true;
    return bp;
}

// Runtime instantiator for a compile-time validated LaunchBlueprint (zero string-parsing overhead)
template <std::size_t MaxElems, std::size_t MaxLinks>
[[nodiscard]] inline std::shared_ptr<Pipeline> instantiate_launch(const LaunchBlueprint<MaxElems, MaxLinks>& bp,
                                                                  bool enable_bus_watch = true) {
    if (!bp.valid) {
        return nullptr;
    }

    auto& pm   = PluginManager::instance();
    auto  pipe = std::make_shared<Pipeline>("solis_pipeline");
    auto  bus  = pipe->get_bus();

    uint64_t watch_id = 0;
    if (enable_bus_watch && bus) {
        watch_id = bus->add_watch(
            [](const solis::MessagePtr& msg) -> bool {
                if (msg) {
                    LogConfig::instance().print_bus_message(*msg);
                }
                return true;
            },
            solis::MessageType::ANY);
    }

    std::vector<std::shared_ptr<Element>> created;
    created.reserve(bp.elem_count);

    for (std::size_t i = 0; i < bp.elem_count; ++i) {
        const auto&       spec = bp.elements[i];
        const std::string type_str(spec.type);
        const std::string inst_name =
            spec.alias.empty() ? (type_str + "_" + std::to_string(i)) : std::string(spec.alias);

        auto elem = pm.create_element(type_str, inst_name);
        if (!elem) {
            if (watch_id) bus->remove_watch(watch_id);
            return nullptr;
        }
        elem->set_type_name(type_str);
        pipe->add_element(elem);
        created.push_back(elem);

        for (std::size_t p = 0; p < spec.prop_count; ++p) {
            (void)elem->set_property(std::string(spec.properties[p].key), std::string(spec.properties[p].value));
        }
    }

    for (std::size_t i = 0; i < bp.link_count; ++i) {
        const auto& link     = bp.links[i];
        auto&       src_elem = created[link.src_idx];
        auto&       dst_elem = created[link.dst_idx];

        const std::string src_pad_name(link.src_pad);
        const std::string dst_pad_name(link.dst_pad);

        auto src_pad = src_pad_name.empty()
                           ? src_elem->request_src_pad()
                           : (src_elem->get_src_pad(src_pad_name) ? src_elem->get_src_pad(src_pad_name)
                                                                  : src_elem->request_src_pad(src_pad_name));

        auto dst_pad = dst_pad_name.empty()
                           ? dst_elem->request_sink_pad()
                           : (dst_elem->get_sink_pad(dst_pad_name) ? dst_elem->get_sink_pad(dst_pad_name)
                                                                   : dst_elem->request_sink_pad(dst_pad_name));

        if (!src_pad || !dst_pad || is_err(src_pad->link(dst_pad))) {
            if (watch_id) bus->remove_watch(watch_id);
            return nullptr;
        }
    }

    if (watch_id) {
        bus->remove_watch(watch_id);
    }
    return pipe;
}

}  // namespace solis::gen
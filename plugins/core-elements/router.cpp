#include "plugin/plugin_abi.hpp"
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class Router : public solis::Element {
 public:
    explicit Router(std::string name) : Element(std::move(name)) {
        set_property("routes", "");
        set_property("location", "");
    }

    // Allocate a new input pad for each upstream link (sink_0, sink_1, ...)
    std::shared_ptr<solis::SinkPad> request_sink_pad(const std::string& name_prefix = "sink") override {
        if (name_prefix != "sink") {
            std::unique_lock<std::shared_mutex> lock(_route_mutex);
            if (auto it = _sink_pads.find(name_prefix); it != _sink_pads.end()) {
                return it->second;
            }
            return create_named_sink_pad_locked(name_prefix);
        }
        return create_new_sink_pad();
    }

    // Allocate an output pad by name ("src_0", "default") or directly by type ("compo.module0")
    std::shared_ptr<solis::SrcPad> request_src_pad(const std::string& name_prefix = "src") override {
        std::unique_lock<std::shared_mutex> lock(_route_mutex);

        std::string pad_name = name_prefix;
        std::string target_type;

        if (name_prefix == "src") {
            pad_name = "src_" + std::to_string(_src_counter++);
        } else if (name_prefix.rfind("src_", 0) == 0 && name_prefix.size() > 4) {
            std::string suffix     = name_prefix.substr(4);
            bool        is_numeric = std::all_of(suffix.begin(), suffix.end(), ::isdigit);
            if (!is_numeric) {
                target_type = suffix;
            }
        } else if (name_prefix != "default") {
            target_type = name_prefix;
            pad_name    = "src_" + name_prefix;
        }

        if (auto it = _src_pads.find(pad_name); it != _src_pads.end()) {
            return it->second;
        }

        solis::TypeDescriptor caps =
            target_type.empty() ? solis::TypeDescriptor("any") : solis::TypeDescriptor(target_type);
        auto src = std::make_shared<solis::SrcPad>(pad_name, caps, this);
        add_src_pad(src);

        if (!target_type.empty()) {
            _type_routes.emplace_back(solis::TypeDescriptor(target_type), src);
            _route_cache.clear();
        } else if (pad_name == "default") {
            _default_pad = src;
            _route_cache.clear();
        }

        return src;
    }

 protected:
    solis::PropertyError on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "routes") {
            if (!value.empty()) {
                parse_inline_routes(value);
            }
            return solis::PropertyError::Success;
        }
        if (key == "location" || key == "config") {
            if (!value.empty()) {
                load_json_file(value);
            }
            return solis::PropertyError::Success;
        }
        return solis::PropertyError::UnkownKey;
    }

 private:
    static std::string trim(const std::string& s) {
        size_t first = s.find_first_not_of(" \t\r\n");
        if (first == std::string::npos) return "";
        size_t last = s.find_last_not_of(" \t\r\n");
        return s.substr(first, last - first + 1);
    }

    static std::vector<std::string> split_top_level(const std::string& str, char delim) {
        std::vector<std::string> parts;
        std::string              current;
        int                      brace_depth = 0;

        for (char c : str) {
            if (c == '{') {
                ++brace_depth;
                current.push_back(c);
            } else if (c == '}') {
                if (brace_depth > 0) --brace_depth;
                current.push_back(c);
            } else if (c == delim && brace_depth == 0) {
                std::string t = trim(current);
                if (!t.empty()) parts.push_back(std::move(t));
                current.clear();
            } else {
                current.push_back(c);
            }
        }
        std::string t = trim(current);
        if (!t.empty()) parts.push_back(std::move(t));
        return parts;
    }

    static std::vector<std::string> expand_braces(const std::string& expr) {
        size_t open_pos = expr.find('{');
        if (open_pos == std::string::npos) {
            return {expr};
        }

        int    depth     = 0;
        size_t close_pos = std::string::npos;
        for (size_t i = open_pos; i < expr.size(); ++i) {
            if (expr[i] == '{') {
                ++depth;
            } else if (expr[i] == '}') {
                --depth;
                if (depth == 0) {
                    close_pos = i;
                    break;
                }
            }
        }

        if (close_pos == std::string::npos) {
            return {expr};
        }

        std::string prefix = expr.substr(0, open_pos);
        std::string body   = expr.substr(open_pos + 1, close_pos - open_pos - 1);
        std::string suffix = expr.substr(close_pos + 1);

        std::vector<std::string> results;
        for (const auto& item : split_top_level(body, ',')) {
            for (const auto& sub : expand_braces(prefix + item + suffix)) {
                results.push_back(sub);
            }
        }
        return results;
    }

    std::vector<std::string> resolve_tokens(const std::string& raw_expr) const {
        std::vector<std::string> out;
        for (const auto& token : split_top_level(raw_expr, '|')) {
            if (!token.empty() && token.front() == '@') {
                auto it = _named_groups.find(token);
                if (it != _named_groups.end()) {
                    out.insert(out.end(), it->second.begin(), it->second.end());
                }
            } else {
                auto expanded = expand_braces(token);
                out.insert(out.end(), expanded.begin(), expanded.end());
            }
        }
        return out;
    }

    std::shared_ptr<solis::SinkPad> create_new_sink_pad() {
        std::unique_lock<std::shared_mutex> lock(_route_mutex);
        uint32_t                            idx      = _sink_counter++;
        std::string                         pad_name = "sink_" + std::to_string(idx);
        return create_named_sink_pad_locked(pad_name);
    }

    std::shared_ptr<solis::SinkPad> create_named_sink_pad_locked(const std::string& pad_name) {
        auto sink = std::make_shared<solis::SinkPad>(pad_name, solis::TypeDescriptor("any"), this,
                                                     [this](const solis::PacketPtr& pkt) { route_packet(pkt); });
        add_sink_pad(sink);
        return sink;
    }

    void bind_rule_locked(const std::vector<std::string>& type_list, const std::vector<std::string>& out_list) {
        for (const auto& out_name : out_list) {
            if (out_name.empty()) continue;

            auto src = get_src_pad(out_name);
            if (!src) {
                solis::TypeDescriptor caps = (type_list.size() == 1 && type_list[0] != "*")
                                                 ? solis::TypeDescriptor(type_list[0])
                                                 : solis::TypeDescriptor("any");
                src = std::make_shared<solis::SrcPad>(out_name, caps, this);
                add_src_pad(src);
            }

            for (const auto& type_name : type_list) {
                if (type_name.empty()) continue;
                if (type_name == "*" || out_name == "default") {
                    _default_pad = src;
                } else {
                    _type_routes.emplace_back(solis::TypeDescriptor(type_name), src);
                }
            }
        }
    }

    void load_json_file(const std::string& file_path) {
        std::ifstream ifs(file_path);
        if (!ifs.is_open()) {
            const int err = errno;
            post_message(solis::MessageType::ERROR, "router: failed to open '" + file_path + "': " + std::strerror(err),
                         file_path, err);
            return;
        }

        try {
            const nlohmann::json root = nlohmann::json::parse(ifs);
            if (!root.is_object()) {
                post_message(solis::MessageType::ERROR, "router: root JSON must be an object", file_path, EINVAL);
                return;
            }

            std::unique_lock<std::shared_mutex> lock(_route_mutex);
            _type_routes.clear();
            _named_groups.clear();
            _route_cache.clear();
            _default_pad.reset();

            // 1. Optional "groups": { "grp_name": ["topic.a", "topic.{b,c}"] }
            if (root.contains("groups") && root["groups"].is_object()) {
                for (const auto& [raw_grp, val] : root["groups"].items()) {
                    std::string grp_name = trim(raw_grp);
                    if (grp_name.empty()) continue;
                    if (grp_name.front() != '@') grp_name = "@" + grp_name;

                    std::vector<std::string> members;
                    if (val.is_string()) {
                        members = resolve_tokens(val.get<std::string>());
                    } else if (val.is_array()) {
                        for (const auto& elem : val) {
                            if (elem.is_string()) {
                                auto expanded = resolve_tokens(elem.get<std::string>());
                                members.insert(members.end(), expanded.begin(), expanded.end());
                            }
                        }
                    }
                    _named_groups[std::move(grp_name)] = std::move(members);
                }
            }

            // 2. "routes": { "@grp_name": "src_0", "sensor.*": ["src_1", "src_2"] }
            if (!root.contains("routes") || !root["routes"].is_object()) {
                post_message(solis::MessageType::ERROR, "router: 'routes' object is required in JSON", file_path,
                             EINVAL);
                return;
            }

            for (const auto& [topic_expr, target_val] : root["routes"].items()) {
                const auto               type_list = resolve_tokens(topic_expr);
                std::vector<std::string> out_list;

                if (target_val.is_string()) {
                    out_list = resolve_tokens(target_val.get<std::string>());
                } else if (target_val.is_array()) {
                    for (const auto& pad_item : target_val) {
                        if (pad_item.is_string()) {
                            auto expanded = resolve_tokens(pad_item.get<std::string>());
                            out_list.insert(out_list.end(), expanded.begin(), expanded.end());
                        }
                    }
                }

                bind_rule_locked(type_list, out_list);
            }
        } catch (const std::exception& ex) {
            post_message(solis::MessageType::ERROR, std::string("router: JSON parse error: ") + ex.what(), file_path,
                         EINVAL);
        }
    }

    // Inline DSL support for quick CLI one-liners: routes="@grp=a|b; @grp:src_0; *:default"
    void parse_inline_routes(const std::string& raw_input) {
        std::unique_lock<std::shared_mutex> lock(_route_mutex);
        _type_routes.clear();
        _named_groups.clear();
        _route_cache.clear();
        _default_pad.reset();

        std::string input = trim(raw_input);
        if (input.size() >= 2 && input.front() == '"' && input.back() == '"') {
            input = input.substr(1, input.size() - 2);
        }

        for (const auto& stmt : split_top_level(input, ';')) {
            auto eq_pos = stmt.find('=');
            if (eq_pos != std::string::npos) {
                std::string group_name = trim(stmt.substr(0, eq_pos));
                std::string group_expr = trim(stmt.substr(eq_pos + 1));
                if (!group_name.empty()) {
                    if (group_name.front() != '@') group_name = "@" + group_name;
                    _named_groups[group_name] = resolve_tokens(group_expr);
                }
                continue;
            }

            auto colon_pos = stmt.find(':');
            if (colon_pos == std::string::npos) continue;

            bind_rule_locked(resolve_tokens(stmt.substr(0, colon_pos)), resolve_tokens(stmt.substr(colon_pos + 1)));
        }
    }

    void route_packet(const solis::PacketPtr& pkt) {
        if (!pkt) return;

        const uint64_t type_id = pkt->type().id;

        // 1. FAST PATH: Lock-free concurrent shared_lock + O(1) FNV-1a lookup
        {
            std::shared_lock<std::shared_mutex> read_lock(_route_mutex);
            auto                                cache_it = _route_cache.find(type_id);
            if (cache_it != _route_cache.end()) {
                for (solis::SrcPad* pad : cache_it->second) {
                    pad->push(pkt);
                }
                return;
            }
        }

        // 2. SLOW PATH (Cache Miss - runs once per unique topic type)
        std::vector<solis::SrcPad*> resolved_pads;
        {
            std::unique_lock<std::shared_mutex> write_lock(_route_mutex);
            auto                                cache_it = _route_cache.find(type_id);
            if (cache_it != _route_cache.end()) {
                resolved_pads = cache_it->second;
            } else {
                std::unordered_set<solis::SrcPad*> seen;
                for (const auto& [expected_type, out_pad] : _type_routes) {
                    if (expected_type.is_compatible_with(pkt->type()) && out_pad && seen.insert(out_pad.get()).second) {
                        resolved_pads.push_back(out_pad.get());
                    }
                }
                if (resolved_pads.empty() && _default_pad) {
                    resolved_pads.push_back(_default_pad.get());
                }
                _route_cache.emplace(type_id, resolved_pads);
            }
        }

        for (solis::SrcPad* pad : resolved_pads) {
            pad->push(pkt);
        }
    }

    uint32_t                                                                      _sink_counter{0};
    uint32_t                                                                      _src_counter{0};
    std::unordered_map<std::string, std::vector<std::string>>                     _named_groups;
    mutable std::shared_mutex                                                     _route_mutex;
    std::unordered_map<uint64_t, std::vector<solis::SrcPad*>>                     _route_cache;
    std::vector<std::pair<solis::TypeDescriptor, std::shared_ptr<solis::SrcPad>>> _type_routes;
    std::shared_ptr<solis::SrcPad>                                                _default_pad;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    Router, "router", SOLIS_PLUGIN_API_VERSION_STR,
    "Many-to-many topic router with O(1) cache, wildcard/brace rules, and JSON location config", "SOLIS Core Team",
    SOLIS_PROPERTY("routes", "string", "",
                   "Inline routing DSL rules (e.g., \"compo.{module0,module1}:src_0; *:default\")"),
    SOLIS_PROPERTY("location", "string", "", "Filesystem path to a JSON routing configuration file"))

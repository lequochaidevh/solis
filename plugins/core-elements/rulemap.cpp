#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <memory>
#include <regex>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

namespace solis {

class RuleMap : public Element {
 public:
    explicit RuleMap(std::string name)
        : Element(std::move(name)),
          _location(""),
          _default_action("drop"),
          _default_type("ctrl.response"),
          _prop_trigger("edge"),
          _prop_cooldown_ms(0) {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                               [this](const PacketPtr& pkt) { on_packet(pkt); }));

        set_property("location", "");
        set_property("trigger", "edge");
        set_property("cooldown-ms", "0");
    }

    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "location") {
            _location = value;
        } else if (key == "trigger") {
            _prop_trigger = value.empty() ? "edge" : value;
        } else if (key == "cooldown-ms") {
            _prop_cooldown_ms = std::max<int64_t>(0, std::stoll(value));
        }
    }

    bool on_state_change(State old_s, State new_s) override {
        (void)old_s;
        if (new_s == State::SOLIS_READY) {
            return load_table();
        }
        return true;
    }

 private:
    enum class TriggerMode { Edge, Level, Once };

    struct MapTarget {
        std::vector<uint8_t>                  bytes;
        std::string                           out_type;
        TriggerMode                           trigger{TriggerMode::Level};
        int64_t                               cooldown_ms{0};
        bool                                  active{false};
        bool                                  fired_once{false};
        std::chrono::steady_clock::time_point last_fired{};
    };

    struct NumericRule {
        std::string field;
        std::string op;
        double      threshold{0.0};
        MapTarget   target;
    };

    static TriggerMode parse_trigger_mode(const std::string& s) {
        if (s == "level") return TriggerMode::Level;
        if (s == "once") return TriggerMode::Once;
        return TriggerMode::Edge;
    }

    static std::string trim(const std::string& s) {
        size_t start = 0;
        while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
            ++start;
        }
        size_t end = s.size();
        while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
            --end;
        }
        return s.substr(start, end - start);
    }

    static bool try_parse_hex_bytes(const std::string& str, std::vector<uint8_t>& out) {
        out.clear();
        std::string cleaned = str;
        for (char& c : cleaned) {
            if (c == ',' || c == ':') c = ' ';
        }
        std::istringstream iss(cleaned);
        std::string        tok;
        while (iss >> tok) {
            if (tok.size() > 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
                tok = tok.substr(2);
            }
            if (tok.empty() || tok.size() > 2 ||
                !std::all_of(tok.begin(), tok.end(), [](unsigned char c) { return std::isxdigit(c); })) {
                out.clear();
                return false;
            }
            out.push_back(static_cast<uint8_t>(std::stoul(tok, nullptr, 16)));
        }
        return !out.empty();
    }

    static std::string to_canonical_hex(const uint8_t* data, size_t len) {
        std::ostringstream oss;
        oss << std::hex << std::uppercase << std::setfill('0');
        for (size_t i = 0; i < len; ++i) {
            if (i > 0) oss << ' ';
            oss << std::setw(2) << static_cast<int>(data[i]);
        }
        return oss.str();
    }

    static bool parse_numeric_expr(const std::string& expr, std::string& field, std::string& op, double& val) {
        static const std::regex re(R"(^\s*([A-Za-z0-9_.-]+)\s*(>=|<=|==|>|<)\s*([-+]?\d+(?:\.\d+)?)\s*$)");
        std::smatch             m;
        if (!std::regex_match(expr, m, re)) return false;
        field = m[1].str();
        op    = m[2].str();
        val   = std::stod(m[3].str());
        return true;
    }

    static bool extract_number(const std::string& payload, const std::string& field, double& out_val) {
        if (!payload.empty() && payload.front() == '{') {
            try {
                const auto j = nlohmann::json::parse(payload);
                if (j.contains(field) && j[field].is_number()) {
                    out_val = j[field].get<double>();
                    return true;
                }
            } catch (...) {
            }
        }
        const std::regex kv_re(field + R"(\s*[:=]\s*([-+]?\d+(?:\.\d+)?))", std::regex_constants::icase);
        std::smatch      m;
        if (std::regex_search(payload, m, kv_re)) {
            out_val = std::stod(m[1].str());
            return true;
        }
        return false;
    }

    static bool compare_op(double lhs, const std::string& op, double rhs) {
        if (op == ">") return lhs > rhs;
        if (op == ">=") return lhs >= rhs;
        if (op == "<") return lhs < rhs;
        if (op == "<=") return lhs <= rhs;
        if (op == "==") return lhs == rhs;
        return false;
    }

    static bool should_trigger(MapTarget& target, std::chrono::steady_clock::time_point now) {
        if (target.trigger == TriggerMode::Once) {
            if (target.fired_once) return false;
            target.fired_once = true;
            target.active     = true;
            target.last_fired = now;
            return true;
        }

        if (target.trigger == TriggerMode::Edge) {
            if (!target.active) {
                target.active     = true;
                target.last_fired = now;
                return true;
            }
            if (target.cooldown_ms > 0) {
                const auto elapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(now - target.last_fired).count();
                if (elapsed >= target.cooldown_ms) {
                    target.last_fired = now;
                    return true;
                }
            }
            return false;
        }

        // TriggerMode::Level
        if (target.cooldown_ms > 0 && target.active) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(now - target.last_fired).count();
            if (elapsed < target.cooldown_ms) {
                return false;
            }
        }
        target.active     = true;
        target.last_fired = now;
        return true;
    }

    bool load_table() {
        if (_location.empty()) {
            post_message(MessageType::ERROR, "rulemapping: 'location' property is empty");
            return false;
        }

        std::ifstream ifs(_location);
        if (!ifs.is_open()) {
            post_message(MessageType::ERROR, "rulemapping: failed to open '" + _location + "'", _location);
            return false;
        }

        try {
            const nlohmann::json root = nlohmann::json::parse(ifs);

            _default_action                 = root.value("default_action", "drop");
            _default_type                   = root.value("default_type", "ctrl.response");
            const std::string root_trigger  = root.value("trigger", _prop_trigger);
            const int64_t     root_cooldown = root.value("cooldown_ms", _prop_cooldown_ms);

            _text_table.clear();
            _hex_table.clear();
            _numeric_rules.clear();

            if (!root.contains("mappings") || !root["mappings"].is_object()) {
                post_message(MessageType::ERROR, "rulemapping: missing 'mappings' object in JSON");
                return false;
            }

            for (const auto& [raw_key, val] : root["mappings"].items()) {
                std::string key_str      = trim(raw_key);
                bool        explicit_hex = false;
                if (key_str.rfind("hex:", 0) == 0) {
                    explicit_hex = true;
                    key_str      = trim(key_str.substr(4));
                }

                std::string field, op;
                double      threshold  = 0.0;
                const bool  is_numeric = !explicit_hex && parse_numeric_expr(key_str, field, op, threshold);

                MapTarget target;
                target.out_type    = _default_type;
                target.trigger     = parse_trigger_mode(is_numeric ? root_trigger : "level");
                target.cooldown_ms = root_cooldown;

                if (val.is_string()) {
                    const std::string    s = val.get<std::string>();
                    std::vector<uint8_t> hex_out;
                    if (explicit_hex && try_parse_hex_bytes(s, hex_out)) {
                        target.bytes = std::move(hex_out);
                    } else {
                        target.bytes.assign(s.begin(), s.end());
                    }
                } else if (val.is_object()) {
                    target.out_type = val.value("out_type", _default_type);
                    if (val.contains("trigger")) {
                        target.trigger = parse_trigger_mode(val.value("trigger", root_trigger));
                    }
                    target.cooldown_ms = val.value("cooldown_ms", root_cooldown);

                    if (val.contains("tx_hex")) {
                        try_parse_hex_bytes(val.value("tx_hex", ""), target.bytes);
                    } else if (val.contains("tx_text")) {
                        const std::string s = val.value("tx_text", "");
                        target.bytes.assign(s.begin(), s.end());
                    }
                }

                if (key_str.empty() || target.bytes.empty()) {
                    continue;
                }

                if (is_numeric) {
                    _numeric_rules.push_back(
                        NumericRule{std::move(field), std::move(op), threshold, std::move(target)});
                    continue;
                }

                std::vector<uint8_t> key_bytes;
                if (try_parse_hex_bytes(key_str, key_bytes)) {
                    _hex_table[to_canonical_hex(key_bytes.data(), key_bytes.size())] = target;
                }
                if (!explicit_hex) {
                    _text_table[key_str] = std::move(target);
                }
            }
        } catch (const std::exception& ex) {
            post_message(MessageType::ERROR, std::string("rulemapping: JSON parse error: ") + ex.what(), _location);
            return false;
        }

        return true;
    }

    void emit_target(const MapTarget& target) {
        const uint64_t ts = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        auto payload = std::make_shared<DynamicBytes>(target.bytes, ts);
        auto out_pkt = Packet::make<DynamicBytes>(std::move(payload), target.out_type);
        _src_pad->push(std::move(out_pkt));
    }

    void on_packet(const PacketPtr& pkt) {
        if (!pkt || !_src_pad) return;

        const uint8_t*                      ptr = nullptr;
        size_t                              len = 0;
        std::shared_ptr<const std::string>  str_keep;
        std::shared_ptr<const DynamicBytes> dyn_keep;

        if (pkt->type().name == "text/plain") {
            str_keep = pkt->get<std::string>();
            if (str_keep) {
                ptr = reinterpret_cast<const uint8_t*>(str_keep->data());
                len = str_keep->size();
            }
        } else {
            dyn_keep = pkt->get<DynamicBytes>();
            if (dyn_keep) {
                ptr = dyn_keep->bytes();
                len = dyn_keep->size();
            }
        }

        if (ptr && len > 0) {
            const auto        now      = std::chrono::steady_clock::now();
            const std::string text_key = trim(std::string(reinterpret_cast<const char*>(ptr), len));

            // 1. Exact text lookup
            auto it_text = _text_table.find(text_key);
            if (it_text != _text_table.end()) {
                if (should_trigger(it_text->second, now)) {
                    emit_target(it_text->second);
                }
                return;
            }

            // 2. Exact hex lookup
            const std::string hex_key = to_canonical_hex(ptr, len);
            auto              it_hex  = _hex_table.find(hex_key);
            if (it_hex != _hex_table.end()) {
                if (should_trigger(it_hex->second, now)) {
                    emit_target(it_hex->second);
                }
                return;
            }

            // 3. Numeric threshold rules (with edge/level/once + cooldown_ms)
            for (auto& rule : _numeric_rules) {
                double val = 0.0;
                if (!extract_number(text_key, rule.field, val)) {
                    continue;
                }
                if (!compare_op(val, rule.op, rule.threshold)) {
                    rule.target.active = false;
                    continue;
                }
                if (should_trigger(rule.target, now)) {
                    emit_target(rule.target);
                }
                return;
            }
        }

        if (_default_action == "pass") {
            _src_pad->push(pkt);
        }
    }

    std::shared_ptr<SrcPad>                    _src_pad;
    std::string                                _location;
    std::string                                _default_action;
    std::string                                _default_type;
    std::string                                _prop_trigger;
    int64_t                                    _prop_cooldown_ms;
    std::unordered_map<std::string, MapTarget> _text_table;
    std::unordered_map<std::string, MapTarget> _hex_table;
    std::vector<NumericRule>                   _numeric_rules;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    RuleMap, "rulemap", SOLIS_PLUGIN_API_VERSION_STR,
    "Maps incoming packet values (text, hex, or numeric rules) to response payloads via JSON", "SOLIS Core Team",
    SOLIS_PROPERTY("location", "string", "", "Path to JSON mapping table file"),
    SOLIS_PROPERTY("trigger", "string", "edge", "Default trigger mode for threshold rules: edge | level | once"),
    SOLIS_PROPERTY("cooldown-ms", "int", "0", "Minimum interval in milliseconds between repeated triggers"))

}  // namespace solis

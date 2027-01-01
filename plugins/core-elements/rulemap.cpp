#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <memory>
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
    using FieldMap = std::unordered_map<std::string, double>;

    explicit RuleMap(std::string name)
        : Element(std::move(name)), _default_action("drop"), _default_type("ctrl.response") {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                               [this](const PacketPtr& pkt) { on_packet(pkt); }));

        (void*)set_property("location", "");
    }

    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "location") {
            _location = value;
            return solis::Result::Ok;
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(State /*old_s*/, State new_s) override {
        if (new_s == State::SOLIS_READY) {
            return load_table() ? solis::Result::Ok : solis::Result::DataLoadFailed;
        }
        return solis::Result::Ok;
    }

 private:
    enum class RuleMode { TriggerEdge, UntilAck };

    // Recursive-descent boolean expression evaluator over State Blackboard
    class ExprEvaluator {
     public:
        ExprEvaluator(const std::string& expr, const FieldMap& state) : _s(expr), _pos(0), _state(state) {}

        bool evaluate(bool& result) {
            skip_ws();
            if (_pos >= _s.size()) return false;
            bool ok = parse_or(result);
            skip_ws();
            return ok && _pos == _s.size();
        }

     private:
        void skip_ws() {
            while (_pos < _s.size() && std::isspace(static_cast<unsigned char>(_s[_pos]))) {
                ++_pos;
            }
        }

        bool match_str(const char* lit) {
            skip_ws();
            const size_t n = std::strlen(lit);
            if (_s.compare(_pos, n, lit) == 0) {
                _pos += n;
                return true;
            }
            return false;
        }

        bool parse_or(bool& out) {
            if (!parse_and(out)) return false;
            while (match_str("||")) {
                bool rhs = false;
                if (!parse_and(rhs)) return false;
                out = out || rhs;
            }
            return true;
        }

        bool parse_and(bool& out) {
            if (!parse_primary(out)) return false;
            while (match_str("&&")) {
                bool rhs = false;
                if (!parse_primary(rhs)) return false;
                out = out && rhs;
            }
            return true;
        }

        bool parse_primary(bool& out) {
            skip_ws();
            if (_pos < _s.size() && _s[_pos] == '(') {
                ++_pos;
                if (!parse_or(out)) return false;
                if (!match_str(")")) return false;
                return true;
            }

            // Parse identifier
            const size_t id_start = _pos;
            while (_pos < _s.size() &&
                   (std::isalnum(static_cast<unsigned char>(_s[_pos])) || _s[_pos] == '_' || _s[_pos] == '.')) {
                ++_pos;
            }
            if (_pos == id_start) return false;
            const std::string var_name = _s.substr(id_start, _pos - id_start);

            // Parse operator
            skip_ws();
            std::string op;
            for (const char* cand : {">=", "<=", "==", "!=", ">", "<"}) {
                if (match_str(cand)) {
                    op = cand;
                    break;
                }
            }
            if (op.empty()) return false;

            // Parse numeric literal
            skip_ws();
            const size_t num_start = _pos;
            if (_pos < _s.size() && (_s[_pos] == '+' || _s[_pos] == '-')) {
                ++_pos;
            }
            bool has_digit = false;
            while (_pos < _s.size() && (std::isdigit(static_cast<unsigned char>(_s[_pos])) || _s[_pos] == '.')) {
                if (std::isdigit(static_cast<unsigned char>(_s[_pos]))) has_digit = true;
                ++_pos;
            }
            if (!has_digit) return false;

            double rhs = 0.0;
            try {
                rhs = std::stod(_s.substr(num_start, _pos - num_start));
            } catch (...) {
                return false;
            }

            // Lookup variable in State Blackboard (returns false if variable not yet received)
            const auto it = _state.find(var_name);
            if (it == _state.end()) {
                out = false;
                return true;
            }

            const double lhs = it->second;
            if (op == ">")
                out = lhs > rhs;
            else if (op == ">=")
                out = lhs >= rhs;
            else if (op == "<")
                out = lhs < rhs;
            else if (op == "<=")
                out = lhs <= rhs;
            else if (op == "==")
                out = std::fabs(lhs - rhs) < 1e-6;
            else if (op == "!=")
                out = std::fabs(lhs - rhs) >= 1e-6;
            else
                return false;

            return true;
        }

        const std::string& _s;
        size_t             _pos;
        const FieldMap&    _state;
    };

    struct RuleEntry {
        std::string                           when_expr;
        bool                                  is_expr{false};
        std::string                           exact_text;
        std::string                           exact_hex;
        std::vector<uint8_t>                  tx_bytes;
        std::string                           out_type;
        RuleMode                              mode{RuleMode::TriggerEdge};
        int64_t                               interval_ms{500};
        std::string                           ack_text;
        std::string                           ack_hex;
        bool                                  active{false};
        std::chrono::steady_clock::time_point last_fired{};
    };

    static std::string trim(const std::string& s) {
        size_t start = 0;
        while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
        size_t end = s.size();
        while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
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

    bool load_table() {
        if (_location.empty()) {
            post_message(MessageType::ERROR, "rulemap: 'location' property is required");
            return false;
        }

        std::ifstream ifs(_location);
        if (!ifs.is_open()) {
            post_message(MessageType::ERROR, "rulemap: failed to open '" + _location + "'", _location);
            return false;
        }

        try {
            const nlohmann::json root = nlohmann::json::parse(ifs);

            _default_action = root.value("default_action", "drop");
            _default_type   = root.value("default_type", "ctrl.response");
            _rules.clear();
            _blackboard.clear();

            if (!root.contains("mappings") || !root["mappings"].is_array()) {
                post_message(MessageType::ERROR, "rulemap: 'mappings' must be an array of rule objects", _location);
                return false;
            }

            for (const auto& item : root["mappings"]) {
                if (!item.is_object()) continue;

                RuleEntry rule;
                rule.when_expr   = trim(item.value("when", ""));
                rule.out_type    = item.value("out_type", _default_type);
                rule.interval_ms = std::max<int64_t>(1, item.value("interval-ms", int64_t{500}));

                const std::string mode_str = item.value("mode", "trigger_edge");
                if (mode_str == "until_ack") {
                    rule.mode = RuleMode::UntilAck;
                } else if (mode_str == "trigger_edge") {
                    rule.mode = RuleMode::TriggerEdge;
                } else {
                    post_message(
                        MessageType::ERROR,
                        "rulemap: unsupported mode '" + mode_str + "' (expected 'trigger_edge' or 'until_ack')",
                        _location);
                    return false;
                }

                if (item.contains("tx_hex")) {
                    if (!try_parse_hex_bytes(item.value("tx_hex", ""), rule.tx_bytes)) {
                        post_message(MessageType::ERROR, "rulemap: invalid 'tx_hex' in rule", _location);
                        return false;
                    }
                } else if (item.contains("tx_text")) {
                    const std::string s = item.value("tx_text", "");
                    rule.tx_bytes.assign(s.begin(), s.end());
                }

                if (item.contains("ack_hex")) {
                    std::vector<uint8_t> ack_b;
                    if (try_parse_hex_bytes(item.value("ack_hex", ""), ack_b)) {
                        rule.ack_hex = to_canonical_hex(ack_b.data(), ack_b.size());
                    }
                } else if (item.contains("ack")) {
                    rule.ack_text = trim(item.value("ack", ""));
                }

                if (rule.when_expr.empty() || rule.tx_bytes.empty()) {
                    continue;
                }

                // Check if 'when' is a boolean comparison expression or exact text/hex match
                bool          dummy_eval = false;
                ExprEvaluator probe(rule.when_expr, _blackboard);
                if (probe.evaluate(dummy_eval)) {
                    rule.is_expr = true;
                } else {
                    rule.exact_text = rule.when_expr;
                    std::vector<uint8_t> key_b;
                    if (try_parse_hex_bytes(rule.when_expr, key_b)) {
                        rule.exact_hex = to_canonical_hex(key_b.data(), key_b.size());
                    }
                }

                _rules.push_back(std::move(rule));
            }
        } catch (const std::exception& ex) {
            post_message(MessageType::ERROR, std::string("rulemap: JSON parse error: ") + ex.what(), _location);
            return false;
        }

        return true;
    }

    void update_blackboard_from_payload(const std::string& text_payload) {
        if (text_payload.empty()) return;

        // Support JSON text payloads (e.g. {"temp": 46.2, "status": 1})
        if (text_payload.front() == '{') {
            try {
                const auto j = nlohmann::json::parse(text_payload);
                if (j.is_object()) {
                    for (const auto& [k, v] : j.items()) {
                        if (v.is_number()) {
                            _blackboard[k] = v.get<double>();
                        }
                    }
                    return;
                }
            } catch (...) {
            }
        }

        // Support key=value or key:value pairs (e.g. "TEMP=46.2, STATUS=1")
        size_t pos = 0;
        while (pos < text_payload.size()) {
            const size_t eq = text_payload.find_first_of("=:", pos);
            if (eq == std::string::npos) break;

            size_t k_end = eq;
            while (k_end > pos && std::isspace(static_cast<unsigned char>(text_payload[k_end - 1]))) {
                --k_end;
            }
            size_t k_start = k_end;
            while (k_start > pos && (std::isalnum(static_cast<unsigned char>(text_payload[k_start - 1])) ||
                                     text_payload[k_start - 1] == '_')) {
                --k_start;
            }

            size_t v_start = eq + 1;
            while (v_start < text_payload.size() && std::isspace(static_cast<unsigned char>(text_payload[v_start]))) {
                ++v_start;
            }
            size_t v_end = v_start;
            if (v_end < text_payload.size() && (text_payload[v_end] == '+' || text_payload[v_end] == '-')) {
                ++v_end;
            }
            bool has_digit = false;
            while (v_end < text_payload.size() &&
                   (std::isdigit(static_cast<unsigned char>(text_payload[v_end])) || text_payload[v_end] == '.')) {
                if (std::isdigit(static_cast<unsigned char>(text_payload[v_end]))) has_digit = true;
                ++v_end;
            }

            if (k_end > k_start && has_digit) {
                try {
                    const std::string key = text_payload.substr(k_start, k_end - k_start);
                    const double      val = std::stod(text_payload.substr(v_start, v_end - v_start));
                    _blackboard[key]      = val;
                } catch (...) {
                }
            }
            pos = std::max(eq + 1, v_end);
        }
    }

    void emit_rule(const RuleEntry& rule) {
        const uint64_t ts = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        auto payload = std::make_shared<DynamicBytes>(rule.tx_bytes, ts);
        auto out_pkt = Packet::make<DynamicBytes>(std::move(payload), rule.out_type);
        _src_pad->push(std::move(out_pkt));
    }

    void on_packet(const PacketPtr& pkt) {
        if (!pkt || !_src_pad) return;

        // 1. Update State Blackboard from zero-copy hardware metadata if present
        auto meta_fields = pkt->get_meta<FieldMap>("hw.fields");
        if (meta_fields) {
            for (const auto& [k, v] : *meta_fields) {
                _blackboard[k] = v;
            }
        }

        // 2. Extract raw bytes for text/hex matching and text-based key=value parsing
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

        std::string text_payload;
        std::string hex_payload;
        if (ptr && len > 0) {
            text_payload = trim(std::string(reinterpret_cast<const char*>(ptr), len));
            hex_payload  = to_canonical_hex(ptr, len);
            if (!meta_fields) {
                update_blackboard_from_payload(text_payload);
            }
        }

        const auto now     = std::chrono::steady_clock::now();
        bool       matched = false;

        for (auto& rule : _rules) {
            // Check ACK cancellation first for until_ack mode
            if (rule.mode == RuleMode::UntilAck && rule.active) {
                if ((!rule.ack_hex.empty() && rule.ack_hex == hex_payload) ||
                    (!rule.ack_text.empty() && rule.ack_text == text_payload)) {
                    rule.active = false;
                    matched     = true;
                    continue;
                }
            }

            bool cond = false;
            if (rule.is_expr) {
                ExprEvaluator eval(rule.when_expr, _blackboard);
                eval.evaluate(cond);
            } else {
                cond = (!rule.exact_hex.empty() && rule.exact_hex == hex_payload) ||
                       (!rule.exact_text.empty() && rule.exact_text == text_payload);
            }

            if (!cond) {
                if (rule.mode == RuleMode::TriggerEdge) {
                    rule.active = false;
                }
                continue;
            }

            matched = true;

            if (rule.mode == RuleMode::TriggerEdge) {
                if (!rule.active) {
                    rule.active     = true;
                    rule.last_fired = now;
                    emit_rule(rule);
                }
            } else if (rule.mode == RuleMode::UntilAck) {
                if (!rule.active) {
                    rule.active     = true;
                    rule.last_fired = now;
                    emit_rule(rule);
                } else {
                    const auto elapsed =
                        std::chrono::duration_cast<std::chrono::milliseconds>(now - rule.last_fired).count();
                    if (elapsed >= rule.interval_ms) {
                        rule.last_fired = now;
                        emit_rule(rule);
                    }
                }
            }
        }

        if (!matched && _default_action == "pass") {
            _src_pad->push(pkt);
        }
    }

    std::shared_ptr<SrcPad> _src_pad;
    std::string             _location;
    std::string             _default_action;
    std::string             _default_type;
    FieldMap                _blackboard;
    std::vector<RuleEntry>  _rules;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(RuleMap, "rulemap", SOLIS_PLUGIN_API_VERSION_STR,
                               "State-blackboard boolean rule engine for SOLIS packets", "SOLIS Core Team",
                               SOLIS_PROPERTY("location", "string", "", "Path to JSON rule mapping table"))

}  // namespace solis
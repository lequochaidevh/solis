#include "element.hpp"

namespace solis {
const std::string& Element::name() const noexcept { return _name; }

State Element::state() const noexcept { return _state; }

Result Element::set_state(State new_state) {
    // Block upward state transitions when an unacknowledged property error is active
    if (new_state != State::SOLIS_NULL && _prop_error != Result::Ok) {
        post_message(
            MessageType::ERROR,
            "Inspect the ERROR above and call acknowledge_property_error() (available after READY) before retrying", "",
            static_cast<int>(_prop_error));
        return Result::InvalidConfig;
    }
    if (_state == new_state) return solis::Result::Ok;
    if (auto result = on_state_change(_state, new_state); is_err(result)) return result;
    _state       = new_state;
    _has_started = true;
    return Result::Ok;
}

std::shared_ptr<SrcPad> Element::get_src_pad(const std::string& name) {
    auto it = _src_pads.find(name);
    return (it != _src_pads.end()) ? it->second : nullptr;
}

std::shared_ptr<SinkPad> Element::get_sink_pad(const std::string& name) {
    auto it = _sink_pads.find(name);
    return (it != _sink_pads.end()) ? it->second : nullptr;
}

Result Element::set_property(const std::string& key, const std::string& value) {
    Result err = on_property_changed(key, value);
    if (err != Result::Ok) {
        static constexpr size_t kMaxErrorMsgBytes = 320;
        static constexpr size_t kMaxValuePreview  = 12;
        _prop_error                               = err;
        std::string safe_val = (value.size() > kMaxValuePreview) ? value.substr(0, kMaxValuePreview) + "..." : value;
        std::string safe_key = (key.size() > kMaxValuePreview) ? key.substr(0, kMaxValuePreview) + "..." : key;
        // Accumulate into bounded _prop_error_msg; suppress further appends once limit is reached
        if (_prop_error_msg.size() - kMaxValuePreview - kMaxValuePreview <= kMaxErrorMsgBytes) {
            if (!_prop_error_msg.empty()) {
                _prop_error_msg += "; ";
            }
            _prop_error_msg += std::string(result_to_string(err)) + ": key='" + safe_key + "', value='" + safe_val +
                               "' on '" + name() + "'";
        }
        post_message(MessageType::ERROR, _prop_error_msg, "key=" + key, static_cast<int>(err));
        return _prop_error;
    }
    _properties[key] = value;
    return Result::Ok;
}

Result Element::set_properties(std::initializer_list<std::pair<std::string_view, std::string_view>> props) {
    for (const auto& [key, value] : props) {
        if (const auto res = set_property(std::string(key), std::string(value)); is_err(res)) {
            return res;
        }
    }
    return Result::Ok;
}

Result Element::acknowledge_property_error() {
    // Disallow clearing initialization errors in SOLIS_NULL to prevent bypassing
    // startup validation and running a misconfigured pipeline with silent defaults.
    // Allowed once the element has already passed initial validation (> SOLIS_NULL).
    if (!_has_started) return Result::NotReady;
    post_message(MessageType::WARNING, _prop_error_msg, "", static_cast<int>(_prop_error));
    _prop_error     = Result::Ok;
    _prop_error_msg = "";
    return _prop_error;
}

std::string Element::get_property(const std::string& key, const std::string& default_val) const {
    auto it = _properties.find(key);
    return (it != _properties.end()) ? it->second : default_val;
}

const std::unordered_map<std::string, std::string>& Element::properties() const noexcept { return _properties; }

Result Element::link_to(Element& next, const std::string& src_name, const std::string& sink_name) {
    auto src  = get_src_pad(src_name);
    auto sink = next.get_sink_pad(sink_name);
    return (src && sink) ? src->link(sink) : Result::PadNotFound;
}

std::shared_ptr<SrcPad> Element::request_src_pad(const std::string& name_prefix) { return get_src_pad(name_prefix); }

std::shared_ptr<SinkPad> Element::request_sink_pad(const std::string& name_prefix) { return get_sink_pad(name_prefix); }

void Element::set_bus(const BusPtr& bus) {
    _bus = bus;
    if (_prop_error != Result::Ok && !_prop_error_msg.empty()) {
        post_message(MessageType::ERROR, _prop_error_msg, "", static_cast<int>(_prop_error));
    }
}

void Element::post_message(MessageType type, const std::string& text, const std::string& debug, int code) {
    if (auto bus = _bus.lock()) {
        bus->post(Message::make(type, name(), text, debug, code));
    }
}

void Element::add_src_pad(std::shared_ptr<SrcPad> pad) { _src_pads[pad->name()] = std::move(pad); }

void Element::add_sink_pad(std::shared_ptr<SinkPad> pad) { _sink_pads[pad->name()] = std::move(pad); }

}  // namespace solis
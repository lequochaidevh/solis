#pragma once
#include "pad.hpp"
#include <unordered_map>
#include <string>
#include <memory>

namespace solis {

enum class State { SOLIS_NULL = 0, SOLIS_READY = 1, SOLIS_PAUSED = 2, SOLIS_PLAYING = 3 };

class Element {
 public:
    explicit Element(std::string name) : _name(std::move(name)) {}
    virtual ~Element() = default;

    const std::string& name() const { return _name; }
    State              state() const { return _state; }

    virtual bool set_state(State new_state) {
        if (_state == new_state) return true;
        if (!on_state_change(_state, new_state)) return false;
        _state = new_state;
        return true;
    }

    std::shared_ptr<SrcPad> get_src_pad(const std::string& name = "src") {
        auto it = _src_pads.find(name);
        return (it != _src_pads.end()) ? it->second : nullptr;
    }

    std::shared_ptr<SinkPad> get_sink_pad(const std::string& name = "sink") {
        auto it = _sink_pads.find(name);
        return (it != _sink_pads.end()) ? it->second : nullptr;
    }

    // link 2 elements
    bool link_to(Element& next, const std::string& src_name = "src", const std::string& sink_name = "sink") {
        auto src  = get_src_pad(src_name);
        auto sink = next.get_sink_pad(sink_name);
        return (src && sink) ? src->link(sink) : false;
    }

    virtual void set_property(const std::string& key, const std::string& value) {
        _properties[key] = value;
        on_property_changed(key, value);
    }

    std::string get_property(const std::string& key, const std::string& default_val = "") const {
        auto it = _properties.find(key);
        return (it != _properties.end()) ? it->second : default_val;
    }

    const std::unordered_map<std::string, std::string>& properties() const { return _properties; }

    virtual std::shared_ptr<SrcPad> request_src_pad(const std::string& name_prefix = "src") {
        return get_src_pad(name_prefix);
    }

 protected:
    virtual void on_property_changed(const std::string& key, const std::string& value) {}

    void add_src_pad(std::shared_ptr<SrcPad> pad) { _src_pads[pad->name()] = std::move(pad); }
    void add_sink_pad(std::shared_ptr<SinkPad> pad) { _sink_pads[pad->name()] = std::move(pad); }

    // Override plugin to open socket, create thread, buffer allocate...
    virtual bool on_state_change(State old_state, State new_state) { return true; }

    std::unordered_map<std::string, std::string> _properties;

    std::string                                               _name;
    State                                                     _state{State::SOLIS_NULL};
    std::unordered_map<std::string, std::shared_ptr<SrcPad>>  _src_pads;
    std::unordered_map<std::string, std::shared_ptr<SinkPad>> _sink_pads;
};

}  // namespace solis
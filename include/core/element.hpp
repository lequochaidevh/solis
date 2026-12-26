#pragma once
#include "pad.hpp"
#include "bus.hpp"
#include "log.hpp"
#include <unordered_map>
#include <string>
#include <memory>
#include <cstdint>
#include <optional>
#include <vector>

namespace solis {

enum class PropertyError : int {
    Success        = 0,
    UnkownKey      = 1001,
    InvalidValue   = 1002,
    MissingRequest = 1003,
    InvalidConfig  = 1004
};

enum class State { SOLIS_NULL = 0, SOLIS_READY = 1, SOLIS_PAUSED = 2, SOLIS_PLAYING = 3 };

class Element {
 public:
    explicit Element(std::string name) : _name(std::move(name)) {}
    virtual ~Element() = default;
    const std::string&       name() const;
    State                    state() const;
    bool                     set_state(State new_state);
    std::shared_ptr<SrcPad>  get_src_pad(const std::string& name = "src");
    std::shared_ptr<SinkPad> get_sink_pad(const std::string& name = "sink");
    void                     set_property(const std::string& key, const std::string& value);
    bool                     acknowledge_property_error();  // To can set_state
    std::string              get_property(const std::string& key, const std::string& default_val = "") const;
    const std::unordered_map<std::string, std::string>& properties() const;
    bool link_to(Element& next, const std::string& src_name = "src", const std::string& sink_name = "sink");
    virtual std::shared_ptr<SrcPad>  request_src_pad(const std::string& name_prefix = "src");
    virtual std::shared_ptr<SinkPad> request_sink_pad(const std::string& name_prefix = "sink");
    void                             set_bus(const BusPtr& bus);
    void post_message(MessageType type, const std::string& text, const std::string& debug = "", int code = 0);

    template <typename Func>
    void for_each_src_pad(Func&& fn) const {
        for (const auto& [name, pad] : _src_pads) fn(pad);
    }

    template <typename Func>
    void for_each_sink_pad(Func&& fn) const {
        for (const auto& [name, pad] : _sink_pads) fn(pad);
    }

    bool has_src_pads() const noexcept { return !_src_pads.empty(); }
    bool has_sink_pads() const noexcept { return !_sink_pads.empty(); }

    const std::string& type_name() const noexcept { return _type_name; }
    void               set_type_name(std::string type_name) { _type_name = std::move(type_name); }

 protected:
    void add_src_pad(std::shared_ptr<SrcPad> pad);
    void add_sink_pad(std::shared_ptr<SinkPad> pad);
    // Override plugin to open socket, create thread, buffer allocate...
    [[nodiscard]] virtual PropertyError on_property_changed(const std::string& /*key*/, const std::string& /*value*/) {
        return PropertyError::UnkownKey;
    }
    virtual bool on_state_change(State /*old_state*/, State /*new_state*/) { return true; }

    std::unordered_map<std::string, std::string>              _properties;
    std::string                                               _name;
    State                                                     _state{State::SOLIS_NULL};
    std::unordered_map<std::string, std::shared_ptr<SrcPad>>  _src_pads;
    std::unordered_map<std::string, std::shared_ptr<SinkPad>> _sink_pads;

    std::string _type_name;

 private:
    std::weak_ptr<Bus> _bus;  // Weak reference so elements never cause circular ownership
    PropertyError      _prop_error{PropertyError::Success};
    std::string        _prop_error_msg{""};
    bool               _initialized{false};
};
}  // namespace solis

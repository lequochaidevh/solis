#pragma once
#include "pad.hpp"
#include "bus.hpp"
#include "log.hpp"
#include "result.hpp"
#include "prop_parse.hpp"

#include <initializer_list>
#include <unordered_map>
#include <string>
#include <memory>
#include <cstdint>
#include <optional>
#include <vector>

namespace solis {

enum class State { SOLIS_NULL = 0, SOLIS_READY = 1, SOLIS_PAUSED = 2, SOLIS_PLAYING = 3 };

class Element {
 public:
    explicit Element(std::string name) : _name(std::move(name)) {}
    virtual ~Element() = default;

    const std::string& name() const noexcept;
    State              state() const noexcept;

    [[nodiscard]] Result set_state(State new_state);
    [[nodiscard]] Result set_property(const std::string& key, const std::string& value);
    [[nodiscard]] Result set_properties(std::initializer_list<std::pair<std::string_view, std::string_view>> props);
    [[nodiscard]] Result link_to(Element& next, const std::string& src_name = "src",
                                 const std::string& sink_name = "sink");

    // Clears pending property errors once the element has reached >= SOLIS_READY
    [[nodiscard]] Result acknowledge_property_error();

    std::shared_ptr<SrcPad>  get_src_pad(const std::string& name = "src");
    std::shared_ptr<SinkPad> get_sink_pad(const std::string& name = "sink");

    std::string get_property(const std::string& key, const std::string& default_val = "") const;
    const std::unordered_map<std::string, std::string>& properties() const noexcept;

    virtual std::shared_ptr<SrcPad>  request_src_pad(const std::string& name_prefix = "src");
    virtual std::shared_ptr<SinkPad> request_sink_pad(const std::string& name_prefix = "sink");

    void set_bus(const BusPtr& bus);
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

    // Plugin hooks for property validation and lifecycle resource management
    [[nodiscard]] virtual Result on_property_changed(const std::string& /*key*/, const std::string& /*value*/) {
        return Result::UnknownKey;
    }

    [[nodiscard]] virtual Result on_state_change(State /*old_state*/, State /*new_state*/) { return Result::Ok; }

    std::unordered_map<std::string, std::string>              _properties;
    const std::string                                         _name;
    State                                                     _state{State::SOLIS_NULL};
    std::unordered_map<std::string, std::shared_ptr<SrcPad>>  _src_pads;
    std::unordered_map<std::string, std::shared_ptr<SinkPad>> _sink_pads;
    std::string                                               _type_name;

 private:
    std::weak_ptr<Bus> _bus;  // Weak reference prevents circular ownership with Pipeline/Bus
    Result             _prop_error{Result::Ok};
    std::string        _prop_error_msg;
    bool               _has_started{false};
};
}  // namespace solis

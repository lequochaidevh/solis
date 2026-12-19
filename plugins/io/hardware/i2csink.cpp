#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "i2c_bus.hpp"
#include "plugin/plugin_abi.hpp"

#include <mutex>
#include <unordered_map>

namespace solis {

class I2CSink : public Element {
 public:
    explicit I2CSink(std::string name)
        : Element(std::move(name)), _device("/dev/i2c-1"), _addr(0x48), _default_reg(-1), _has_default_reg(false) {
        _sink_pad = std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                              [this](const PacketPtr& pkt) { handle_packet(pkt); });
        add_sink_pad(_sink_pad);

        set_property("device", "/dev/i2c-1");
        set_property("location", "");
    }

    ~I2CSink() override {
        std::lock_guard<std::mutex> lock(_io_mtx);
        _bus.close();
    }

    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "device") {
            _device = hw::I2CBus::normalize_device(value);
        } else if (key == "location") {
            _location = value;
        }
    }

    bool on_state_change(State /*old_s*/, State new_s) override {
        std::lock_guard<std::mutex> lock(_io_mtx);

        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (!load_table()) {
                return false;
            }
            if (!_bus.is_open()) {
                std::string err_msg;
                int         err_code = 0;
                if (!_bus.open(_device, _addr, err_msg, err_code)) {
                    post_message(MessageType::ERROR, "i2csink: " + err_msg, _device, err_code);
                    return false;
                }
            }
        } else if (new_s == State::SOLIS_NULL) {
            _bus.close();
        }

        return true;
    }

 private:
    bool load_table() {
        _type_to_reg.clear();
        _default_reg     = -1;
        _has_default_reg = false;

        nlohmann::json j;
        std::string    err_msg;
        int            err_code = 0;
        if (!hw::load_protocol_json(_location, "i2csink", j, err_msg, err_code)) {
            post_message(MessageType::ERROR, err_msg, _location, err_code);
            return false;
        }

        int parsed_addr = 0;
        if (j.contains("addr")) {
            if (!hw::json_get_int(j, "addr", parsed_addr)) {
                post_message(MessageType::ERROR, "i2csink: invalid 'addr' in '" + _location + "'", _location, EINVAL);
                return false;
            }
            _addr = static_cast<uint16_t>(parsed_addr & 0x7F);
        }

        if (j.contains("default_reg")) {
            if (!hw::json_get_int(j, "default_reg", _default_reg)) {
                post_message(MessageType::ERROR, "i2csink: invalid 'default_reg' in '" + _location + "'", _location,
                             EINVAL);
                return false;
            }
            _has_default_reg = true;
        }

        if (j.contains("routes") && j["routes"].is_array()) {
            for (const auto& item : j["routes"]) {
                const std::string pkt_type   = item.value("type", "");
                int               target_reg = 0;
                if (pkt_type.empty() || !hw::json_get_int(item, "reg", target_reg)) {
                    post_message(MessageType::ERROR, "i2csink: each route requires valid 'type' and 'reg'", _location,
                                 EINVAL);
                    return false;
                }
                _type_to_reg[pkt_type] = target_reg;
            }
        }

        if (_type_to_reg.empty() && !_has_default_reg) {
            post_message(MessageType::ERROR, "i2csink: JSON must define 'routes' array or 'default_reg'", _location,
                         EINVAL);
            return false;
        }

        return true;
    }

    void handle_packet(const PacketPtr& pkt) {
        if (!pkt || !pkt->has_data()) {
            return;
        }

        auto dyn_bytes = pkt->get<DynamicBytes>();
        if (!dyn_bytes) {
            return;
        }

        std::lock_guard<std::mutex> lock(_io_mtx);
        if (!_bus.is_open()) {
            return;
        }

        int        target_reg = _default_reg;
        const auto it         = _type_to_reg.find(pkt->type().name);
        if (it != _type_to_reg.end()) {
            target_reg = it->second;
        } else if (!_has_default_reg) {
            return;
        }

        std::string err_msg;
        int         err_code = 0;
        if (!_bus.write_bytes(target_reg, dyn_bytes->bytes(), dyn_bytes->size(), err_msg, err_code)) {
            post_message(MessageType::ERROR, "i2csink: " + err_msg, _device, err_code);
        }
    }

    std::shared_ptr<SinkPad> _sink_pad;
    std::string              _device;
    std::string              _location;

    uint16_t                             _addr;
    int                                  _default_reg;
    bool                                 _has_default_reg;
    std::unordered_map<std::string, int> _type_to_reg;

    std::mutex _io_mtx;
    hw::I2CBus _bus;
};

}  // namespace solis

SOLIS_DEFINE_PLUGIN_WITH_PROPS(solis::I2CSink, "i2csink", SOLIS_PLUGIN_API_VERSION_STR,
                               "JSON table-driven Linux I2C slave writer", "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/i2c-1",
                                              "I2C device path or bus number (e.g., /dev/i2c-8 or 8)"),
                               SOLIS_PROPERTY("location", "string", "", "Path to JSON register mapping table"))

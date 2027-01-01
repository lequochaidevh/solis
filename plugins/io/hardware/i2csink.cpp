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
    explicit I2CSink(std::string name) : Element(std::move(name)), _device("/dev/i2c-1") {
        _sink_pad = std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                              [this](const PacketPtr& pkt) { handle_packet(pkt); });
        add_sink_pad(_sink_pad);

        (void*)set_property("device", "/dev/i2c-1");
        (void*)set_property("location", "");
    }

    ~I2CSink() override {
        std::lock_guard<std::mutex> lock(_io_mtx);
        _bus.close();
    }

    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "device") {
            _device = hw::I2CBus::normalize_device(value);
            return solis::Result::Ok;
        } else if (key == "location") {
            _location = value;
            return solis::Result::Ok;
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(State /*old_s*/, State new_s) override {
        std::lock_guard<std::mutex> lock(_io_mtx);

        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (!load_table()) {
                return solis::Result::DataLoadFailed;
            }
            if (!_bus.is_open()) {
                std::string err_msg;
                int         err_code = 0;
                if (!_bus.open(_device, err_msg, err_code)) {
                    post_message(MessageType::ERROR, "i2csink: " + err_msg, _device, err_code);
                    return solis::Result::DeviceOpenFailed;
                }
            }
        } else if (new_s == State::SOLIS_NULL) {
            _bus.close();
        }

        return solis::Result::Ok;
    }

 private:
    struct RouteTarget {
        uint16_t addr{0x48};
        int      reg{-1};
    };

    bool parse_slave_block(const nlohmann::json& block) {
        if (!block.is_object()) {
            post_message(MessageType::ERROR, "i2csink: each slave entry must be a JSON object", _location, EINVAL);
            return false;
        }
        if (block.contains("device")) {
            post_message(MessageType::ERROR, "i2csink: 'device' must be configured via CLI property, not inside JSON",
                         _location, EINVAL);
            return false;
        }

        uint16_t slave_addr  = 0x48;
        int      parsed_addr = 0;
        if (block.contains("addr")) {
            if (!hw::json_get_int(block, "addr", parsed_addr)) {
                post_message(MessageType::ERROR, "i2csink: invalid 'addr' in '" + _location + "'", _location, EINVAL);
                return false;
            }
            slave_addr = static_cast<uint16_t>(parsed_addr & 0x7F);
        }

        if (!block.contains("routes") || !block["routes"].is_array() || block["routes"].empty()) {
            post_message(MessageType::ERROR, "i2csink: each slave block requires non-empty 'routes' array", _location,
                         EINVAL);
            return false;
        }

        for (const auto& item : block["routes"]) {
            const std::string pkt_type   = item.value("type", "");
            int               target_reg = -1;
            if (pkt_type.empty() || !hw::json_get_int(item, "reg", target_reg)) {
                post_message(MessageType::ERROR, "i2csink: each route requires valid 'type' and 'reg'", _location,
                             EINVAL);
                return false;
            }
            _routes[pkt_type] = RouteTarget{slave_addr, target_reg};
        }

        return true;
    }

    bool load_table() {
        _routes.clear();

        nlohmann::json j;
        std::string    err_msg;
        int            err_code = 0;
        if (!hw::load_protocol_json(_location, "i2csink", j, err_msg, err_code)) {
            post_message(MessageType::ERROR, err_msg, _location, err_code);
            return false;
        }

        if (j.is_array()) {
            if (j.empty()) {
                post_message(MessageType::ERROR, "i2csink: empty slave array in '" + _location + "'", _location,
                             EINVAL);
                return false;
            }
            for (const auto& block : j) {
                if (!parse_slave_block(block)) return false;
            }
            return true;
        }

        return parse_slave_block(j);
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

        const auto it = _routes.find(pkt->type().name);
        if (it == _routes.end()) {
            return;
        }

        std::string err_msg;
        int         err_code = 0;
        if (!_bus.write_bytes(it->second.addr, it->second.reg, dyn_bytes->bytes(), dyn_bytes->size(), err_msg,
                              err_code)) {
            post_message(MessageType::ERROR, "i2csink: " + err_msg, _device, err_code);
        }
    }

    std::shared_ptr<SinkPad>                     _sink_pad;
    std::string                                  _device;
    std::string                                  _location;
    std::unordered_map<std::string, RouteTarget> _routes;
    std::mutex                                   _io_mtx;
    hw::I2CBus                                   _bus;
};

}  // namespace solis

SOLIS_DEFINE_PLUGIN_WITH_PROPS(solis::I2CSink, "i2csink", SOLIS_PLUGIN_API_VERSION_STR,
                               "Multi-slave JSON table-driven Linux I2C master writer", "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/i2c-1",
                                              "I2C device path or bus number (e.g., /dev/i2c-8 or 8)"),
                               SOLIS_PROPERTY("location", "string", "", "Path to JSON register mapping table"))

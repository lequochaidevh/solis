#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "spi_bus.hpp"

#include <mutex>
#include <unordered_map>

namespace solis {

class SPISink : public Element {
 public:
    explicit SPISink(std::string name) : Element(std::move(name)), _device("/dev/spidev0") {
        _sink_pad = std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                              [this](const PacketPtr& pkt) { handle_packet(pkt); });
        add_sink_pad(_sink_pad);

        (void*)set_property("device", "/dev/spidev0");
        (void*)set_property("location", "");
    }

    ~SPISink() override {
        std::lock_guard<std::mutex> lock(_io_mtx);
        _bus.close_all();
    }

    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "device") {
            _device = value;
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
            if (!_bus.has_slaves()) {
                for (const auto& cfg : _slave_configs) {
                    std::string err_msg;
                    int         err_code = 0;
                    if (!_bus.open_slave(_device, cfg, err_msg, err_code)) {
                        post_message(MessageType::ERROR, "spisink: " + err_msg, _device, err_code);
                        _bus.close_all();
                        return solis::Result::DeviceOpenFailed;
                    }
                }
            }
        } else if (new_s == State::SOLIS_NULL) {
            _bus.close_all();
        }

        return solis::Result::Ok;
    }

 private:
    struct RouteTarget {
        uint8_t              cs{0};
        std::vector<uint8_t> tx_prefix;
    };

    bool parse_slave_block(const nlohmann::json& block) {
        if (!block.is_object()) {
            post_message(MessageType::ERROR, "spisink: each slave entry must be a JSON object", _location, EINVAL);
            return false;
        }
        if (block.contains("device")) {
            post_message(MessageType::ERROR, "spisink: 'device' must be configured via CLI property, not inside JSON",
                         _location, EINVAL);
            return false;
        }

        hw::SPIBus::SlaveConfig cfg{};
        int                     tmp = 0;
        if (hw::json_get_int(block, "cs", tmp) && tmp >= 0) {
            cfg.cs = static_cast<uint8_t>(tmp);
        }
        if (hw::json_get_int(block, "mode", tmp)) {
            cfg.mode = static_cast<uint8_t>(tmp & 0x03);
        }
        if (hw::json_get_int(block, "bits", tmp) && tmp > 0) {
            cfg.bits = static_cast<uint8_t>(tmp);
        }
        if (block.contains("speed_hz") && block["speed_hz"].is_number_unsigned()) {
            cfg.speed_hz = std::max<uint32_t>(1000, block["speed_hz"].get<uint32_t>());
        }

        if (!block.contains("routes") || !block["routes"].is_array() || block["routes"].empty()) {
            post_message(MessageType::ERROR, "spisink: each slave block requires non-empty 'routes' array", _location,
                         EINVAL);
            return false;
        }

        for (const auto& item : block["routes"]) {
            const std::string pkt_type = item.value("type", "");
            if (pkt_type.empty()) {
                post_message(MessageType::ERROR, "spisink: each route requires 'type'", _location, EINVAL);
                return false;
            }
            RouteTarget target{};
            target.cs = cfg.cs;
            if (item.contains("reg") && item["reg"].is_string()) {
                if (!hw::parse_hex_bytes(item["reg"].get<std::string>(), target.tx_prefix)) {
                    post_message(MessageType::ERROR, "spisink: invalid 'reg' for '" + pkt_type + "'", _location,
                                 EINVAL);
                    return false;
                }
            }
            _routes[pkt_type] = std::move(target);
        }

        _slave_configs.push_back(cfg);
        return true;
    }

    bool load_table() {
        _slave_configs.clear();
        _routes.clear();

        nlohmann::json j;
        std::string    err_msg;
        int            err_code = 0;
        if (!hw::load_protocol_json(_location, "spisink", j, err_msg, err_code)) {
            post_message(MessageType::ERROR, err_msg, _location, err_code);
            return false;
        }

        if (j.is_array()) {
            if (j.empty()) {
                post_message(MessageType::ERROR, "spisink: empty slave array in '" + _location + "'", _location,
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
        if (!_bus.has_slaves()) {
            return;
        }

        const auto it = _routes.find(pkt->type().name);
        if (it == _routes.end()) {
            return;
        }

        const auto&    target      = it->second;
        const uint8_t* payload_ptr = dyn_bytes->bytes();
        const size_t   payload_len = dyn_bytes->size();
        const size_t   total_len   = target.tx_prefix.size() + payload_len;
        if (total_len == 0) {
            return;
        }

        std::string err_msg;
        int         err_code = 0;

        if (target.tx_prefix.empty()) {
            if (!_bus.transfer(target.cs, payload_ptr, nullptr, payload_len, err_msg, err_code)) {
                post_message(MessageType::ERROR, "spisink: " + err_msg, _device, err_code);
            }
            return;
        }

        constexpr size_t     kStackCap = 64;
        uint8_t              stack_buf[kStackCap];
        std::vector<uint8_t> heap_buf;
        uint8_t* tx_ptr = (total_len <= kStackCap) ? stack_buf : (heap_buf.resize(total_len), heap_buf.data());

        std::memcpy(tx_ptr, target.tx_prefix.data(), target.tx_prefix.size());
        if (payload_len > 0) {
            std::memcpy(tx_ptr + target.tx_prefix.size(), payload_ptr, payload_len);
        }

        if (!_bus.transfer(target.cs, tx_ptr, nullptr, total_len, err_msg, err_code)) {
            post_message(MessageType::ERROR, "spisink: " + err_msg, _device, err_code);
        }
    }

    std::shared_ptr<SinkPad>                     _sink_pad;
    std::string                                  _device;
    std::string                                  _location;
    std::vector<hw::SPIBus::SlaveConfig>         _slave_configs;
    std::unordered_map<std::string, RouteTarget> _routes;
    std::mutex                                   _io_mtx;
    hw::SPIBus                                   _bus;
};

}  // namespace solis

SOLIS_DEFINE_PLUGIN_WITH_PROPS(solis::SPISink, "spisink", SOLIS_PLUGIN_API_VERSION_STR,
                               "Multi-CS JSON table-driven Linux SPI master writer", "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/spidev0",
                                              "SPI bus path or number (e.g., /dev/spidev0 or 0)"),
                               SOLIS_PROPERTY("location", "string", "", "Path to JSON SPI command routing table"))

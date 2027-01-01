#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "i2c_bus.hpp"
#include "plugin/plugin_abi.hpp"

#include <memory>
#include <mutex>

namespace solis {

class I2CSrc : public Element {
 public:
    explicit I2CSrc(std::string name) : Element(std::move(name)), _device("/dev/i2c-1") {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        (void*)set_property("device", "/dev/i2c-1");
        (void*)set_property("location", "");
    }

    ~I2CSrc() override {
        stop_all_workers();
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

    solis::Result on_state_change(State old_s, State new_s) override {
        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (!load_table()) {
                return solis::Result::DataLoadFailed;
            }
            if (!_bus.is_open()) {
                std::string err_msg;
                int         err_code = 0;
                if (!_bus.open(_device, err_msg, err_code)) {
                    post_message(MessageType::ERROR, "i2csrc: " + err_msg, _device, err_code);
                    solis::Result::DeviceOpenFailed;
                }
            }
        }

        if (new_s == State::SOLIS_PLAYING) {
            for (auto& slave : _slaves) {
                if (!slave->worker.is_running()) {
                    SlaveUnit* raw_ptr = slave.get();
                    slave->worker.start(slave->interval_ms, [this, raw_ptr]() { return poll_slave(*raw_ptr); });
                }
            }
        } else if (old_s == State::SOLIS_PLAYING && new_s < State::SOLIS_PLAYING) {
            stop_all_workers();
        }

        if (new_s == State::SOLIS_NULL) {
            stop_all_workers();
            _bus.close();
        }

        return solis::Result::Ok;
    }

 private:
    struct I2CField {
        int             reg{0};
        hw::FieldSchema schema;
    };

    struct SlaveUnit {
        uint16_t              addr{0x48};
        uint64_t              interval_ms{100};
        std::string           type_name{"sensor.i2c"};
        std::vector<I2CField> fields;
        size_t                total_read_len{0};
        hw::PolledWorker      worker;
    };

    void stop_all_workers() {
        for (auto& slave : _slaves) {
            slave->worker.stop();
        }
    }

    bool parse_slave_block(const nlohmann::json& block) {
        if (!block.is_object()) {
            post_message(MessageType::ERROR, "i2csrc: each slave entry must be a JSON object", _location, EINVAL);
            return false;
        }
        if (block.contains("device")) {
            post_message(MessageType::ERROR, "i2csrc: 'device' must be configured via CLI property, not inside JSON",
                         _location, EINVAL);
            return false;
        }

        auto unit        = std::make_unique<SlaveUnit>();
        int  parsed_addr = 0;
        if (block.contains("addr")) {
            if (!hw::json_get_int(block, "addr", parsed_addr)) {
                post_message(MessageType::ERROR, "i2csrc: invalid 'addr' in '" + _location + "'", _location, EINVAL);
                return false;
            }
            unit->addr = static_cast<uint16_t>(parsed_addr & 0x7F);
        }

        if (block.contains("interval-ms") && block["interval-ms"].is_number_unsigned()) {
            unit->interval_ms = std::max<uint64_t>(1, block["interval-ms"].get<uint64_t>());
        }

        if (block.contains("type") && block["type"].is_string()) {
            const std::string t = block["type"].get<std::string>();
            if (!t.empty()) {
                unit->type_name = t;
            }
        }

        std::string                  err_msg;
        std::vector<hw::FieldSchema> schemas;
        if (!hw::parse_field_schema(block, "i2csrc", schemas, unit->total_read_len, err_msg)) {
            post_message(MessageType::ERROR, err_msg, _location, EINVAL);
            return false;
        }

        const auto& raw_fields = block["fields"];
        for (size_t i = 0; i < schemas.size(); ++i) {
            I2CField entry{};
            entry.schema = std::move(schemas[i]);
            if (entry.schema.len == 0) {
                entry.schema.len = 1;
                unit->total_read_len += 1;
            }
            if (!hw::json_get_int(raw_fields[i], "reg", entry.reg)) {
                post_message(MessageType::ERROR, "i2csrc: invalid 'reg' in 'fields'", _location, EINVAL);
                return false;
            }
            unit->fields.push_back(std::move(entry));
        }

        if (unit->total_read_len == 0) {
            return false;
        }
        _slaves.push_back(std::move(unit));
        return true;
    }

    bool load_table() {
        stop_all_workers();
        _slaves.clear();

        nlohmann::json j;
        std::string    err_msg;
        int            err_code = 0;
        if (!hw::load_protocol_json(_location, "i2csrc", j, err_msg, err_code)) {
            post_message(MessageType::ERROR, err_msg, _location, err_code);
            return false;
        }

        if (j.is_array()) {
            if (j.empty()) {
                post_message(MessageType::ERROR, "i2csrc: empty slave array in '" + _location + "'", _location, EINVAL);
                return false;
            }
            for (const auto& block : j) {
                if (!parse_slave_block(block)) return false;
            }
            return true;
        }

        return parse_slave_block(j);
    }

    bool poll_slave(SlaveUnit& unit) {
        std::vector<uint8_t> rx_buf(unit.total_read_len, 0);
        hw::FieldMap         decoded_fields;
        std::string          err_msg;
        int                  err_code = 0;

        {
            std::lock_guard<std::mutex> lock(_bus_mtx);
            size_t                      offset = 0;
            for (const auto& f : unit.fields) {
                uint8_t* slice = rx_buf.data() + offset;
                if (!_bus.read_bytes(unit.addr, f.reg, slice, f.schema.len, err_msg, err_code)) {
                    post_message(MessageType::ERROR, "i2csrc: " + err_msg, _device, err_code);
                    return false;
                }
                if (!f.schema.name.empty() && f.schema.format != hw::DataFormat::Bytes) {
                    decoded_fields[f.schema.name] = hw::decode_numeric_field(slice, f.schema.len, f.schema);
                }
                offset += f.schema.len;
            }
        }

        const uint64_t timestamp_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        auto dyn_payload = std::make_shared<DynamicBytes>(std::move(rx_buf), timestamp_ns);
        auto pkt         = Packet::make<DynamicBytes>(std::move(dyn_payload), unit.type_name);
        if (!decoded_fields.empty()) {
            pkt->append_meta<hw::FieldMap>(std::make_shared<hw::FieldMap>(std::move(decoded_fields)), "hw.fields");
        }

        if (_src_pad) {
            _src_pad->push(std::move(pkt));
        }
        return true;
    }

    std::shared_ptr<SrcPad>                 _src_pad;
    std::string                             _device;
    std::string                             _location;
    std::vector<std::unique_ptr<SlaveUnit>> _slaves;
    std::mutex                              _bus_mtx;
    hw::I2CBus                              _bus;
};

}  // namespace solis

SOLIS_DEFINE_PLUGIN_WITH_PROPS(solis::I2CSrc, "i2csrc", SOLIS_PLUGIN_API_VERSION_STR,
                               "Multi-slave JSON schema-driven Linux I2C master source", "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/i2c-1",
                                              "I2C device path or bus number (e.g., /dev/i2c-8 or 8)"),
                               SOLIS_PROPERTY("location", "string", "", "Path to JSON register schema file"))

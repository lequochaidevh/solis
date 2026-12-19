#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "i2c_bus.hpp"
#include "plugin/plugin_abi.hpp"

namespace solis {

class I2CSrc : public Element {
 public:
    explicit I2CSrc(std::string name)
        : Element(std::move(name)), _device("/dev/i2c-1"), _addr(0x48), _interval_ms(100), _type_name("sensor.i2c") {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        set_property("device", "/dev/i2c-1");
        set_property("location", "");
    }

    ~I2CSrc() override {
        _worker.stop();
        _bus.close();
    }

    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "device") {
            _device = hw::I2CBus::normalize_device(value);
        } else if (key == "location") {
            _location = value;
        }
    }

    bool on_state_change(State old_s, State new_s) override {
        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (!load_table()) {
                return false;
            }
            if (!_bus.is_open()) {
                std::string err_msg;
                int         err_code = 0;
                if (!_bus.open(_device, _addr, err_msg, err_code)) {
                    post_message(MessageType::ERROR, "i2csrc: " + err_msg, _device, err_code);
                    return false;
                }
            }
        }

        if (new_s == State::SOLIS_PLAYING && !_worker.is_running()) {
            _worker.start(_interval_ms, [this]() { return read_and_emit(); });
        } else if (old_s == State::SOLIS_PLAYING && new_s < State::SOLIS_PLAYING) {
            _worker.stop();
        }

        if (new_s == State::SOLIS_NULL) {
            _worker.stop();
            _bus.close();
        }

        return true;
    }

 private:
    struct I2CField {
        int             reg{0};
        hw::FieldSchema schema;
    };

    bool load_table() {
        _fields.clear();
        _total_read_len = 0;

        nlohmann::json j;
        std::string    err_msg;
        int            err_code = 0;
        if (!hw::load_protocol_json(_location, "i2csrc", j, err_msg, err_code)) {
            post_message(MessageType::ERROR, err_msg, _location, err_code);
            return false;
        }

        int parsed_addr = 0;
        if (j.contains("addr")) {
            if (!hw::json_get_int(j, "addr", parsed_addr)) {
                post_message(MessageType::ERROR, "i2csrc: invalid 'addr' in '" + _location + "'", _location, EINVAL);
                return false;
            }
            _addr = static_cast<uint16_t>(parsed_addr & 0x7F);
        }

        if (j.contains("interval_ms") && j["interval_ms"].is_number_unsigned()) {
            _interval_ms = std::max<uint64_t>(1, j["interval_ms"].get<uint64_t>());
        }

        if (j.contains("type") && j["type"].is_string()) {
            const std::string t = j["type"].get<std::string>();
            if (!t.empty()) {
                _type_name = t;
            }
        }

        std::vector<hw::FieldSchema> schemas;
        if (!hw::parse_field_schema(j, "i2csrc", schemas, _total_read_len, err_msg)) {
            post_message(MessageType::ERROR, err_msg, _location, EINVAL);
            return false;
        }

        const auto& raw_fields = j["fields"];
        for (size_t i = 0; i < schemas.size(); ++i) {
            I2CField entry{};
            entry.schema = std::move(schemas[i]);
            if (entry.schema.len == 0) {
                entry.schema.len = 1;
                _total_read_len += 1;
            }
            if (!hw::json_get_int(raw_fields[i], "reg", entry.reg)) {
                post_message(MessageType::ERROR, "i2csrc: invalid 'reg' in 'fields'", _location, EINVAL);
                return false;
            }
            _fields.push_back(std::move(entry));
        }

        return _total_read_len > 0;
    }

    bool read_and_emit() {
        std::vector<uint8_t> rx_buf(_total_read_len, 0);
        hw::FieldMap         decoded_fields;
        std::string          err_msg;
        int                  err_code = 0;

        size_t offset = 0;
        for (const auto& f : _fields) {
            uint8_t* slice = rx_buf.data() + offset;
            if (!_bus.read_bytes(f.reg, slice, f.schema.len, err_msg, err_code)) {
                post_message(MessageType::ERROR, "i2csrc: " + err_msg, _device, err_code);
                return false;
            }
            if (!f.schema.name.empty() && f.schema.format != hw::DataFormat::Bytes) {
                decoded_fields[f.schema.name] = hw::decode_numeric_field(slice, f.schema.len, f.schema);
            }
            offset += f.schema.len;
        }

        const uint64_t timestamp_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        auto dyn_payload = std::make_shared<DynamicBytes>(std::move(rx_buf), timestamp_ns);
        auto pkt         = Packet::make<DynamicBytes>(std::move(dyn_payload), _type_name);
        if (!decoded_fields.empty()) {
            pkt->set_meta<hw::FieldMap>(std::make_shared<hw::FieldMap>(std::move(decoded_fields)), "hw.fields");
        }

        if (_src_pad) {
            _src_pad->push(std::move(pkt));
        }
        return true;
    }

    std::shared_ptr<SrcPad> _src_pad;
    std::string             _device;
    std::string             _location;

    uint16_t              _addr;
    uint64_t              _interval_ms;
    std::string           _type_name;
    std::vector<I2CField> _fields;
    size_t                _total_read_len{0};

    hw::I2CBus       _bus;
    hw::PolledWorker _worker;
};

}  // namespace solis

SOLIS_DEFINE_PLUGIN_WITH_PROPS(solis::I2CSrc, "i2csrc", SOLIS_PLUGIN_API_VERSION_STR,
                               "JSON schema-driven Linux I2C master source", "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/i2c-1",
                                              "I2C device path or bus number (e.g., /dev/i2c-8 or 8)"),
                               SOLIS_PROPERTY("location", "string", "", "Path to JSON register schema file"))

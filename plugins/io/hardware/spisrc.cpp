#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "spi_bus.hpp"

#include <memory>

namespace solis {

class SPISrc : public Element {
 public:
    explicit SPISrc(std::string name) : Element(std::move(name)), _device("/dev/spidev0") {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        (void*)set_property("device", "/dev/spidev0");
        (void*)set_property("location", "");
    }

    ~SPISrc() override {
        stop_all_workers();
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

    solis::Result on_state_change(State old_s, State new_s) override {
        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (!load_table()) {
                return solis::Result::DataLoadFailed;
            }
            if (!_bus.has_slaves()) {
                for (const auto& slave : _slaves) {
                    std::string err_msg;
                    int         err_code = 0;
                    if (!_bus.open_slave(_device, slave->cfg, err_msg, err_code)) {
                        post_message(MessageType::ERROR, "spisrc: " + err_msg, _device, err_code);
                        _bus.close_all();
                        return solis::Result::DeviceOpenFailed;
                    }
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
            _bus.close_all();
        }

        return solis::Result::Ok;
    }

 private:
    struct SPIField {
        std::vector<uint8_t> tx_frame;
        size_t               skip_bytes{0};
        hw::FieldSchema      schema;
    };

    struct SlaveUnit {
        hw::SPIBus::SlaveConfig cfg;
        uint64_t                interval_ms{100};
        std::string             type_name{"sensor.spi"};
        std::vector<SPIField>   fields;
        size_t                  total_rx_len{0};
        hw::PolledWorker        worker;
    };

    void stop_all_workers() {
        for (auto& slave : _slaves) {
            slave->worker.stop();
        }
    }

    bool parse_slave_block(const nlohmann::json& block) {
        if (!block.is_object()) {
            post_message(MessageType::ERROR, "spisrc: each slave entry must be a JSON object", _location, EINVAL);
            return false;
        }
        if (block.contains("device")) {
            post_message(MessageType::ERROR, "spisrc: 'device' must be configured via CLI property, not inside JSON",
                         _location, EINVAL);
            return false;
        }

        auto unit = std::make_unique<SlaveUnit>();
        int  tmp  = 0;
        if (hw::json_get_int(block, "cs", tmp) && tmp >= 0) {
            unit->cfg.cs = static_cast<uint8_t>(tmp);
        }
        if (hw::json_get_int(block, "mode", tmp)) {
            unit->cfg.mode = static_cast<uint8_t>(tmp & 0x03);
        }
        if (hw::json_get_int(block, "bits", tmp) && tmp > 0) {
            unit->cfg.bits = static_cast<uint8_t>(tmp);
        }
        if (block.contains("speed_hz") && block["speed_hz"].is_number_unsigned()) {
            unit->cfg.speed_hz = std::max<uint32_t>(1000, block["speed_hz"].get<uint32_t>());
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
        if (!hw::parse_field_schema(block, "spisrc", schemas, unit->total_rx_len, err_msg)) {
            post_message(MessageType::ERROR, err_msg, _location, EINVAL);
            return false;
        }

        const auto& raw_fields = block["fields"];
        for (size_t i = 0; i < schemas.size(); ++i) {
            SPIField entry{};
            entry.schema = std::move(schemas[i]);

            std::vector<uint8_t> cmd_bytes;
            if (raw_fields[i].contains("reg") && raw_fields[i]["reg"].is_string()) {
                if (!hw::parse_hex_bytes(raw_fields[i]["reg"].get<std::string>(), cmd_bytes)) {
                    post_message(MessageType::ERROR, "spisrc: invalid 'reg' in 'fields'", _location, EINVAL);
                    return false;
                }
            }

            if (entry.schema.len == 0) {
                if (cmd_bytes.empty()) {
                    post_message(MessageType::ERROR, "spisrc: field requires 'reg' or 'len > 0'", _location, EINVAL);
                    return false;
                }
                entry.schema.len = cmd_bytes.size();
                unit->total_rx_len += entry.schema.len;
                entry.skip_bytes = 0;
                entry.tx_frame   = std::move(cmd_bytes);
            } else {
                entry.skip_bytes = cmd_bytes.size();
                entry.tx_frame   = std::move(cmd_bytes);
                entry.tx_frame.resize(entry.skip_bytes + entry.schema.len, 0x00);
            }

            unit->fields.push_back(std::move(entry));
        }

        if (unit->total_rx_len == 0) {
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
        if (!hw::load_protocol_json(_location, "spisrc", j, err_msg, err_code)) {
            post_message(MessageType::ERROR, err_msg, _location, err_code);
            return false;
        }

        if (j.is_array()) {
            if (j.empty()) {
                post_message(MessageType::ERROR, "spisrc: empty slave array in '" + _location + "'", _location, EINVAL);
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
        std::vector<uint8_t> out_buf;
        out_buf.reserve(unit.total_rx_len);

        hw::FieldMap         decoded_fields;
        std::vector<uint8_t> rx_scratch;
        std::string          err_msg;
        int                  err_code = 0;

        for (const auto& f : unit.fields) {
            rx_scratch.assign(f.tx_frame.size(), 0);
            if (!_bus.transfer(unit.cfg.cs, f.tx_frame.data(), rx_scratch.data(), f.tx_frame.size(), err_msg,
                               err_code)) {
                post_message(MessageType::ERROR, "spisrc: " + err_msg, _device, err_code);
                return false;
            }
            const uint8_t* slice = rx_scratch.data() + f.skip_bytes;
            out_buf.insert(out_buf.end(), slice, slice + f.schema.len);

            if (!f.schema.name.empty() && f.schema.format != hw::DataFormat::Bytes) {
                decoded_fields[f.schema.name] = hw::decode_numeric_field(slice, f.schema.len, f.schema);
            }
        }

        const uint64_t timestamp_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        auto dyn_payload = std::make_shared<DynamicBytes>(std::move(out_buf), timestamp_ns);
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
    hw::SPIBus                              _bus;
};

}  // namespace solis

SOLIS_DEFINE_PLUGIN_WITH_PROPS(solis::SPISrc, "spisrc", SOLIS_PLUGIN_API_VERSION_STR,
                               "Multi-CS JSON schema-driven Linux SPI master source", "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/spidev0",
                                              "SPI bus path or number (e.g., /dev/spidev0 or 0)"),
                               SOLIS_PROPERTY("location", "string", "", "Path to JSON SPI transfer schema file"))

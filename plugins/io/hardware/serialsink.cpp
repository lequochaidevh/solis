#define ASIO_STANDALONE
#include <asio.hpp>

#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "serial_bus.hpp"
#include "plugin/plugin_abi.hpp"

namespace solis {

class SerialSink : public Element {
 public:
    explicit SerialSink(std::string name)
        : Element(std::move(name)), _device("/dev/ttyUSB0"), _baudrate(115200), _append_newline(false) {
        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                               [this](const PacketPtr& pkt) { handle_packet(pkt); }));

        (void*)set_property("device", "/dev/ttyUSB0");
        (void*)set_property("baudrate", "115200");
        (void*)set_property("location", "");
    }

    ~SerialSink() override {
        std::lock_guard<std::mutex> lock(_write_mutex);
        _bus.close();
    }

    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        int parsed = 0;
        if (key == "device") {
            _device = value;
            return solis::Result::Ok;
        } else if (key == "location") {
            _location = value;
            return solis::Result::Ok;
        } else if (key == "baudrate" && hw::parse_int(value, parsed) && parsed >= 0) {
            _baudrate = static_cast<unsigned int>(parsed);
            return solis::Result::Ok;
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(State old_s, State new_s) override {
        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (!load_table()) {
                return solis::Result::DataLoadFailed;
            }
            std::lock_guard<std::mutex> lock(_write_mutex);
            if (!_bus.is_open()) {
                std::string err_msg;
                int         err_code = 0;
                if (!_bus.open(_device, _baudrate, O_WRONLY | O_NOCTTY | O_NONBLOCK, false, "serialsink", err_msg,
                               err_code, _char_size, _parity, _stop_bits)) {
                    post_message(MessageType::ERROR, err_msg, _device, err_code);
                    return solis::Result::DeviceOpenFailed;
                }
            }
        }
        if (new_s == State::SOLIS_NULL) {
            std::lock_guard<std::mutex> lock(_write_mutex);
            _bus.close();
            _routes.clear();
        }

        return solis::Result::Ok;
    }

 private:
    bool load_table() {
        _routes.clear();

        nlohmann::json root;
        std::string    err_msg;
        int            err_code = 0;
        if (!hw::load_protocol_json(_location, "serialsink", root, err_msg, err_code)) {
            post_message(MessageType::ERROR, err_msg, _location, err_code);
            return false;
        }

        _append_newline = root.value("append_newline", false);
        _parity         = root.value("parity", "none");
        _stop_bits      = root.value("stop_bits", 1);
        _char_size      = root.value("char_size", 8);

        if (!root.contains("routes") || !root["routes"].is_array() || root["routes"].empty()) {
            post_message(MessageType::ERROR, "serialsink: requires non-empty 'routes' array", _location, EINVAL);
            return false;
        }

        for (const auto& item : root["routes"]) {
            std::string pkt_type = item.is_string() ? item.get<std::string>() : item.value("type", "");
            if (pkt_type.empty()) {
                post_message(MessageType::ERROR, "serialsink: each route requires valid 'type'", _location, EINVAL);
                return false;
            }
            _routes.insert(std::move(pkt_type));
        }
        return true;
    }

    void handle_packet(const PacketPtr& pkt) {
        if (!pkt || !pkt->has_data()) return;

        auto dyn = pkt->get<DynamicBytes>();
        if (!dyn || dyn->empty()) return;

        if (_routes.find(pkt->type().name) == _routes.end()) return;

        static const uint8_t            nl = 0x0A;
        std::vector<asio::const_buffer> buffers;
        buffers.reserve(2);
        buffers.push_back(asio::buffer(dyn->bytes(), dyn->size()));
        if (_append_newline) {
            buffers.push_back(asio::buffer(&nl, 1));
        }

        std::lock_guard<std::mutex> lock(_write_mutex);
        asio::error_code            ec;
        _bus.with_stream([&](auto& stream) { asio::write(stream, buffers, ec); });

        if (ec) {
            post_message(MessageType::ERROR, "serialsink: write failed on '" + _device + "': " + ec.message(), _device,
                         ec.value());
        }
    }

    hw::SerialBus                   _bus;
    std::string                     _device;
    std::string                     _location;
    unsigned int                    _baudrate;
    std::string                     _parity;
    int                             _stop_bits;
    int                             _char_size;
    bool                            _append_newline;
    std::unordered_set<std::string> _routes;
    std::mutex                      _write_mutex;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(SerialSink, "serialsink", SOLIS_PLUGIN_API_VERSION_STR,
                               "Writes SOLIS DynamicBytes packets to UART, USB-CDC, or raw character device",
                               "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/ttyUSB0",
                                              "Target device node path (/dev/ttyUSB0, /dev/ttyACM0)"),
                               SOLIS_PROPERTY("baudrate", "int", "115200", "UART baudrate (0 for raw non-TTY devices)"),
                               SOLIS_PROPERTY("location", "string", "", "Required JSON route table file path"))

}  // namespace solis

#define ASIO_STANDALONE
#include <asio.hpp>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "serial_bus.hpp"
#include "plugin/plugin_abi.hpp"

namespace solis {

class SerialSrc : public Element {
 public:
    explicit SerialSrc(std::string name)
        : Element(std::move(name)),
          _device("/dev/ttyUSB0"),
          _baudrate(115200),
          _max_bytes(4096),
          _frame_size(64),
          _delimiter(0x0A),
          _running(false) {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        (void*)set_property("device", "/dev/ttyUSB0");
        (void*)set_property("baudrate", "115200");
        (void*)set_property("location", "");
    }

    ~SerialSrc() override {
        stop_worker();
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
            if (!load_protocol()) {
                return solis::Result::DataLoadFailed;
            }
            if (!_bus.is_open()) {
                std::string err_msg;
                int         err_code = 0;
                if (!_bus.open(_device, _baudrate, O_RDONLY | O_NOCTTY | O_NONBLOCK, true, "serialsrc", err_msg,
                               err_code, _char_size, _parity, _stop_bits)) {
                    post_message(MessageType::ERROR, err_msg, _device, err_code);
                    return solis::Result::DeviceOpenFailed;
                }
            }
        }

        if (new_s == State::SOLIS_PLAYING && !_running.load(std::memory_order_acquire)) {
            start_worker();
        } else if (old_s == State::SOLIS_PLAYING && new_s < State::SOLIS_PLAYING) {
            stop_worker();
        }

        if (new_s == State::SOLIS_NULL) {
            stop_worker();
            _bus.close();
            _fields.clear();
        }

        return solis::Result::Ok;
    }

 private:
    bool load_protocol() {
        nlohmann::json root;
        std::string    err_msg;
        int            err_code = 0;

        if (!hw::load_protocol_json(_location, "serialsrc", root, err_msg, err_code)) {
            post_message(MessageType::ERROR, err_msg, _location, err_code);
            return false;
        }

        _type_name  = root.value("type", "");
        _framing    = root.value("framing", "");
        _parity     = root.value("parity", "none");
        _stop_bits  = root.value("stop_bits", 1);
        _char_size  = root.value("char_size", 8);
        _max_bytes  = 4096;
        _frame_size = 0;
        _delimiter  = 0x0A;
        _fields.clear();

        if (_type_name.empty()) {
            post_message(MessageType::ERROR, "serialsrc: 'type' is required in JSON", _location, EINVAL);
            return false;
        }
        if (_framing != "raw" && _framing != "fixed" && _framing != "delimiter") {
            post_message(MessageType::ERROR, "serialsrc: 'framing' must be raw | fixed | delimiter", _location, EINVAL);
            return false;
        }

        int tmp = 0;
        if (hw::json_get_int(root, "max_bytes", tmp) && tmp > 0) {
            _max_bytes = static_cast<size_t>(tmp);
        }
        if (hw::json_get_int(root, "frame_size", tmp) && tmp > 0) {
            _frame_size = static_cast<size_t>(tmp);
        }
        if (hw::json_get_int(root, "delimiter", tmp) && tmp >= 0 && tmp <= 0xFF) {
            _delimiter = static_cast<uint8_t>(tmp);
        }

        if (root.contains("fields")) {
            size_t total_len = 0;
            if (!hw::parse_field_schema(root, "serialsrc", _fields, total_len, err_msg)) {
                post_message(MessageType::ERROR, err_msg, _location, EINVAL);
                return false;
            }
            if (_frame_size == 0) {
                _frame_size = total_len;
            }
        }

        if (_framing == "fixed" && _frame_size == 0) {
            post_message(MessageType::ERROR, "serialsrc: 'frame_size' (or 'fields') required for framing=fixed",
                         _location, EINVAL);
            return false;
        }

        return true;
    }

    void start_worker() {
        _running.store(true, std::memory_order_release);
        _bus.io().restart();
        _delim_buf.consume(_delim_buf.size());

        schedule_read();

        _worker = std::thread([this]() {
            _bus.io().run();
            _running.store(false, std::memory_order_release);
        });
    }

    void stop_worker() {
        _running.store(false, std::memory_order_release);
        _bus.cancel();
        _bus.io().stop();
        if (_worker.joinable()) {
            _worker.join();
        }
    }

    void schedule_read() {
        if (!_running.load(std::memory_order_acquire)) {
            return;
        }
        _bus.with_stream([this](auto& stream) {
            if (_framing == "fixed") {
                auto payload = std::make_shared<std::vector<uint8_t>>(_frame_size);
                asio::async_read(stream, asio::buffer(*payload),
                                 [this, payload](const asio::error_code& ec, std::size_t n) mutable {
                                     if (ec) {
                                         handle_read_error(ec);
                                         return;
                                     }
                                     payload->resize(n);
                                     emit_packet(std::move(payload));
                                     schedule_read();
                                 });
            } else if (_framing == "delimiter") {
                asio::async_read_until(stream, _delim_buf, static_cast<char>(_delimiter),
                                       [this](const asio::error_code& ec, std::size_t n) {
                                           if (ec) {
                                               handle_read_error(ec);
                                               return;
                                           }
                                           auto payload = std::make_shared<std::vector<uint8_t>>(n);
                                           asio::buffer_copy(asio::buffer(*payload), _delim_buf.data(), n);
                                           _delim_buf.consume(n);
                                           emit_packet(std::move(payload));
                                           schedule_read();
                                       });
            } else {
                auto payload = std::make_shared<std::vector<uint8_t>>(_max_bytes);
                stream.async_read_some(asio::buffer(*payload),
                                       [this, payload](const asio::error_code& ec, std::size_t n) mutable {
                                           if (ec) {
                                               handle_read_error(ec);
                                               return;
                                           }
                                           if (n > 0) {
                                               payload->resize(n);
                                               emit_packet(std::move(payload));
                                           }
                                           schedule_read();
                                       });
            }
        });
    }

    void emit_packet(std::shared_ptr<std::vector<uint8_t>> buf) {
        if (!buf || buf->empty()) {
            return;
        }
        const uint64_t ts_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        hw::FieldMap decoded;
        if (!_fields.empty()) {
            size_t offset = 0;
            for (const auto& spec : _fields) {
                if (offset + spec.len > buf->size()) break;
                if (spec.format != hw::DataFormat::Bytes && !spec.name.empty()) {
                    decoded[spec.name] = hw::decode_numeric_field(buf->data() + offset, spec.len, spec);
                }
                offset += spec.len;
            }
        }

        auto pkt = Packet::make<DynamicBytes>(std::make_shared<DynamicBytes>(std::move(*buf), ts_ns), _type_name);
        if (!decoded.empty()) {
            pkt->append_meta<hw::FieldMap>(std::make_shared<hw::FieldMap>(std::move(decoded)), "hw.fields");
        }
        if (_src_pad) {
            _src_pad->push(std::move(pkt));
        }
    }

    void handle_read_error(const asio::error_code& ec) {
        if (ec == asio::error::operation_aborted || !_running.load(std::memory_order_acquire)) {
            return;
        }
        if (ec == asio::error::eof) {
            post_message(MessageType::EOS, "EOF on " + _device);
            return;
        }
        post_message(MessageType::ERROR, "serialsrc read error: " + ec.message(), _device, ec.value());
    }

    std::shared_ptr<SrcPad>      _src_pad;
    hw::SerialBus                _bus;
    std::string                  _device;
    std::string                  _location;
    unsigned int                 _baudrate;
    std::string                  _parity;
    int                          _stop_bits;
    int                          _char_size;
    std::string                  _type_name;
    std::string                  _framing;
    size_t                       _max_bytes;
    size_t                       _frame_size;
    uint8_t                      _delimiter;
    std::vector<hw::FieldSchema> _fields;
    asio::streambuf              _delim_buf{4096};
    std::atomic<bool>            _running;
    std::thread                  _worker;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(SerialSrc, "serialsrc", SOLIS_PLUGIN_API_VERSION_STR,
                               "Asio-backed UART, USB-CDC, and raw character device byte stream source",
                               "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/ttyUSB0",
                                              "Device node path (/dev/ttyUSB0, /dev/ttyACM0)"),
                               SOLIS_PROPERTY("baudrate", "int", "115200", "UART baudrate (0 for raw non-TTY devices)"),
                               SOLIS_PROPERTY("location", "string", "", "Required JSON protocol schema file path"))
}  // namespace solis

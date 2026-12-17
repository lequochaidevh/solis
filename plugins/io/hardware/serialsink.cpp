#define ASIO_STANDALONE
#include <asio.hpp>

#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <mutex>
#include <string>
#include <unistd.h>
#include <vector>

#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

namespace solis {

class SerialSink : public Element {
 public:
    explicit SerialSink(std::string name)
        : Element(std::move(name)),
          _device("/dev/ttyUSB0"),
          _baudrate(115200),
          _parity("none"),
          _stop_bits(1),
          _char_size(8),
          _append_newline(false) {
        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                               [this](const PacketPtr& pkt) { write_packet(pkt); }));

        set_property("device", "/dev/ttyUSB0");
        set_property("baudrate", "115200");
        set_property("parity", "none");
        set_property("stop-bits", "1");
        set_property("char-size", "8");
        set_property("append-newline", "false");
    }

    ~SerialSink() override { close_device(); }

    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "device") {
            _device = value;
        } else if (key == "baudrate") {
            _baudrate = static_cast<unsigned int>(std::stoul(value));
        } else if (key == "parity") {
            _parity = value;
        } else if (key == "stop-bits") {
            _stop_bits = std::stoi(value);
        } else if (key == "char-size") {
            _char_size = std::stoi(value);
        } else if (key == "append-newline") {
            _append_newline = (value == "true" || value == "1");
        }
    }

    bool on_state_change(State old_s, State new_s) override {
        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (!is_device_open() && !open_device()) {
                return false;
            }
        }
        if (new_s == State::SOLIS_NULL) {
            close_device();
        }
        return true;
    }

 private:
    bool is_device_open() const {
        return (_serial_port && _serial_port->is_open()) || (_raw_stream && _raw_stream->is_open());
    }

    bool open_device() {
        std::lock_guard<std::mutex> lock(_write_mutex);
        asio::error_code            ec;

        int fd = ::open(_device.c_str(), O_WRONLY | O_NOCTTY | O_NONBLOCK);
        if (fd < 0) {
            const int err = errno;
            post_message(MessageType::ERROR, "serialsink: failed to open '" + _device + "': " + std::strerror(err),
                         _device, err);
            return false;
        }

        if (_baudrate > 0) {
            _serial_port = std::make_unique<asio::serial_port>(_io);
            _serial_port->assign(fd, ec);
            if (ec) {
                ::close(fd);
                post_message(MessageType::ERROR, "serialsink: failed to assign '" + _device + "': " + ec.message(),
                             _device, ec.value());
                _serial_port.reset();
                return false;
            }

            _serial_port->set_option(asio::serial_port_base::baud_rate(_baudrate), ec);
            _serial_port->set_option(asio::serial_port_base::character_size(static_cast<unsigned int>(_char_size)), ec);

            asio::serial_port_base::parity::type p_type = asio::serial_port_base::parity::none;
            if (_parity == "odd")
                p_type = asio::serial_port_base::parity::odd;
            else if (_parity == "even")
                p_type = asio::serial_port_base::parity::even;
            _serial_port->set_option(asio::serial_port_base::parity(p_type), ec);

            asio::serial_port_base::stop_bits::type s_type = asio::serial_port_base::stop_bits::one;
            if (_stop_bits == 2) s_type = asio::serial_port_base::stop_bits::two;
            _serial_port->set_option(asio::serial_port_base::stop_bits(s_type), ec);

            _serial_port->set_option(asio::serial_port_base::flow_control(asio::serial_port_base::flow_control::none),
                                     ec);
            return true;
        }

        _raw_stream = std::make_unique<asio::posix::stream_descriptor>(_io, fd);
        return true;
    }

    void close_device() {
        std::lock_guard<std::mutex> lock(_write_mutex);
        asio::error_code            ec;
        if (_serial_port) {
            if (_serial_port->is_open()) {
                _serial_port->close(ec);
            }
            _serial_port.reset();
        }
        if (_raw_stream) {
            if (_raw_stream->is_open()) {
                _raw_stream->close(ec);
            }
            _raw_stream.reset();
        }
    }

    void write_packet(const PacketPtr& pkt) {
        if (!pkt) return;

        std::vector<asio::const_buffer>     buffers;
        std::shared_ptr<const std::string>  str_keep;
        std::shared_ptr<const DynamicBytes> dyn_keep;
        static const uint8_t                nl = 0x0A;

        if (pkt->type().name == "text/plain") {
            str_keep = pkt->get<std::string>();
            if (!str_keep || str_keep->empty()) return;
            buffers.push_back(asio::buffer(str_keep->data(), str_keep->size()));
        } else {
            dyn_keep = pkt->get<DynamicBytes>();
            if (!dyn_keep || dyn_keep->empty()) return;
            buffers.push_back(asio::buffer(dyn_keep->bytes(), dyn_keep->size()));
        }

        if (_append_newline) {
            buffers.push_back(asio::buffer(&nl, 1));
        }

        std::lock_guard<std::mutex> lock(_write_mutex);
        asio::error_code            ec;
        if (_serial_port && _serial_port->is_open()) {
            asio::write(*_serial_port, buffers, ec);
        } else if (_raw_stream && _raw_stream->is_open()) {
            asio::write(*_raw_stream, buffers, ec);
        }

        if (ec) {
            post_message(MessageType::ERROR, "serialsink: write failed on '" + _device + "': " + ec.message(), _device,
                         ec.value());
        }
    }

    std::string  _device;
    unsigned int _baudrate;
    std::string  _parity;
    int          _stop_bits;
    int          _char_size;
    bool         _append_newline;

    std::mutex                                      _write_mutex;
    asio::io_context                                _io{1};
    std::unique_ptr<asio::serial_port>              _serial_port;
    std::unique_ptr<asio::posix::stream_descriptor> _raw_stream;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(SerialSink, "serialsink", SOLIS_PLUGIN_API_VERSION_STR,
                               "Writes SOLIS packets to UART, USB-CDC, or raw character device", "SOLIS Core Team",
                               SOLIS_PROPERTY("device", "string", "/dev/ttyUSB0",
                                              "Target device node path (/dev/ttyUSB0, /dev/ttyACM0)"),
                               SOLIS_PROPERTY("baudrate", "int", "115200",
                                              "UART baudrate (set 0 for raw non-TTY char/USB devices)"),
                               SOLIS_PROPERTY("parity", "string", "none", "UART parity: none | odd | even"),
                               SOLIS_PROPERTY("stop-bits", "int", "1", "UART stop bits: 1 | 2"),
                               SOLIS_PROPERTY("char-size", "int", "8", "UART data bits: 5..8"),
                               SOLIS_PROPERTY("append-newline", "bool", "false", "Append 0x0A byte after each packet"))

}  // namespace solis

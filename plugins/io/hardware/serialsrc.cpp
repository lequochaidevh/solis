#define ASIO_STANDALONE
#include <asio.hpp>

#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <string>
#include <thread>
#include <unistd.h>
#include <vector>

#include "element.hpp"
#include "log.hpp"
#include "packet.hpp"
#include "pad.hpp"
#include "plugin/plugin_abi.hpp"

namespace solis {

class SerialSrc : public Element {
 public:
    explicit SerialSrc(std::string name)
        : Element(std::move(name)),
          _device("/dev/ttyUSB0"),
          _type_name("bytes.raw"),
          _framing("raw"),
          _baudrate(115200),
          _max_bytes(4096),
          _frame_size(64),
          _delimiter(0x0A),
          _parity("none"),
          _stop_bits(1),
          _char_size(8),
          _running(false) {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        set_property("device", "/dev/ttyUSB0");
        set_property("baudrate", "115200");
        set_property("framing", "raw");
        set_property("frame-size", "64");
        set_property("delimiter", "0x0A");
        set_property("max-bytes", "4096");
        set_property("parity", "none");
        set_property("stop-bits", "1");
        set_property("char-size", "8");
        set_property("type", "bytes.raw");
    }

    ~SerialSrc() override {
        stop_worker();
        close_device();
    }

    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "device") {
            _device = value;
        } else if (key == "type") {
            _type_name = value.empty() ? "bytes.raw" : value;
        } else if (key == "framing") {
            _framing = value;
        } else if (key == "baudrate") {
            _baudrate = static_cast<unsigned int>(std::stoul(value));
        } else if (key == "max-bytes") {
            _max_bytes = std::max<size_t>(1, std::stoull(value));
        } else if (key == "frame-size") {
            _frame_size = std::max<size_t>(1, std::stoull(value));
        } else if (key == "delimiter") {
            _delimiter = parse_delimiter(value);
        } else if (key == "parity") {
            _parity = value;
        } else if (key == "stop-bits") {
            _stop_bits = std::stoi(value);
        } else if (key == "char-size") {
            _char_size = std::stoi(value);
        }
    }

    bool on_state_change(State old_s, State new_s) override {
        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (!is_device_open() && !open_device()) {
                return false;
            }
        }

        if (new_s == State::SOLIS_PLAYING && !_running.load(std::memory_order_acquire)) {
            start_worker();
        } else if (old_s == State::SOLIS_PLAYING && new_s < State::SOLIS_PLAYING) {
            stop_worker();
        }

        if (new_s == State::SOLIS_NULL) {
            stop_worker();
            close_device();
        }

        return true;
    }

 private:
    static uint8_t parse_delimiter(const std::string& val) {
        if (val.empty()) {
            return 0x0A;
        }
        if (val == "\\n") return 0x0A;
        if (val == "\\r") return 0x0D;
        if (val == "\\0") return 0x00;
        if (val.size() > 2 && val[0] == '0' && (val[1] == 'x' || val[1] == 'X')) {
            return static_cast<uint8_t>(std::stoul(val, nullptr, 16));
        }
        if (std::all_of(val.begin(), val.end(), ::isdigit)) {
            return static_cast<uint8_t>(std::stoul(val, nullptr, 10));
        }
        return static_cast<uint8_t>(val[0]);
    }

    bool is_device_open() const {
        return (_serial_port && _serial_port->is_open()) || (_raw_stream && _raw_stream->is_open());
    }

    bool open_device() {
        _io.restart();
        asio::error_code ec;

        // baudrate > 0: configure UART / USB-CDC via asio::serial_port
        if (_baudrate > 0) {
            _serial_port = std::make_unique<asio::serial_port>(_io);
            _serial_port->open(_device, ec);
            if (ec) {
                post_message(MessageType::ERROR,
                             "serialsrc: failed to open serial port '" + _device + "': " + ec.message(), _device,
                             ec.value());
                _serial_port.reset();
                return false;
            }

            _serial_port->set_option(asio::serial_port_base::baud_rate(_baudrate), ec);
            if (ec) {
                post_message(MessageType::ERROR,
                             "serialsrc: invalid baudrate " + std::to_string(_baudrate) + ": " + ec.message(), _device,
                             ec.value());
                close_device();
                return false;
            }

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

            // Flush stale kernel RX bytes on open
            ::tcflush(_serial_port->native_handle(), TCIFLUSH);
            return true;
        }

        // baudrate == 0: raw POSIX character device / USB bulk / FIFO / hidraw
        int fd = ::open(_device.c_str(), O_RDONLY | O_NOCTTY | O_NONBLOCK);
        if (fd < 0) {
            const int err = errno;
            post_message(MessageType::ERROR,
                         "serialsrc: failed to open raw device '" + _device + "': " + std::strerror(err), _device, err);
            return false;
        }

        _raw_stream = std::make_unique<asio::posix::stream_descriptor>(_io, fd);
        return true;
    }

    void close_device() {
        asio::error_code ec;
        if (_serial_port) {
            if (_serial_port->is_open()) {
                _serial_port->cancel(ec);
                _serial_port->close(ec);
            }
            _serial_port.reset();
        }
        if (_raw_stream) {
            if (_raw_stream->is_open()) {
                _raw_stream->cancel(ec);
                _raw_stream->close(ec);
            }
            _raw_stream.reset();
        }
    }

    void start_worker() {
        _running.store(true, std::memory_order_release);
        _io.restart();
        _delim_buf.consume(_delim_buf.size());

        schedule_read();

        _worker = std::thread([this]() {
            _io.run();
            _running.store(false, std::memory_order_release);
        });
    }

    void stop_worker() {
        _running.store(false, std::memory_order_release);
        asio::error_code ec;
        if (_serial_port && _serial_port->is_open()) {
            _serial_port->cancel(ec);
        }
        if (_raw_stream && _raw_stream->is_open()) {
            _raw_stream->cancel(ec);
        }
        _io.stop();
        if (_worker.joinable()) {
            _worker.join();
        }
    }

    template <typename AsyncReadStream>
    void dispatch_stream_read(AsyncReadStream& stream) {
        if (_framing == "fixed") {
            // Exact N-byte framing directly into the packet's std::vector<uint8_t>
            auto payload = std::make_shared<std::vector<uint8_t>>(_frame_size);
            asio::async_read(stream, asio::buffer(*payload),
                             [this, payload](const asio::error_code& ec, std::size_t bytes_transferred) mutable {
                                 if (ec) {
                                     handle_read_error(ec);
                                     return;
                                 }
                                 payload->resize(bytes_transferred);
                                 emit_packet(std::move(payload));
                                 if (_running.load(std::memory_order_acquire)) {
                                     schedule_read();
                                 }
                             });
        } else if (_framing == "delimiter") {
            // Reactor-level delimiter framing (e.g. 0x0A newline or 0x00 COBS)
            asio::async_read_until(stream, _delim_buf, static_cast<char>(_delimiter),
                                   [this](const asio::error_code& ec, std::size_t bytes_transferred) {
                                       if (ec) {
                                           if (ec == asio::error::not_found && _delim_buf.size() >= _max_bytes) {
                                               // Flush oversized frame to avoid unbounded memory growth
                                               auto payload = std::make_shared<std::vector<uint8_t>>(_delim_buf.size());
                                               asio::buffer_copy(asio::buffer(*payload), _delim_buf.data());
                                               _delim_buf.consume(_delim_buf.size());
                                               emit_packet(std::move(payload));
                                               if (_running.load(std::memory_order_acquire)) {
                                                   schedule_read();
                                               }
                                               return;
                                           }
                                           handle_read_error(ec);
                                           return;
                                       }

                                       auto payload = std::make_shared<std::vector<uint8_t>>(bytes_transferred);
                                       asio::buffer_copy(asio::buffer(*payload), _delim_buf.data(), bytes_transferred);
                                       _delim_buf.consume(bytes_transferred);
                                       emit_packet(std::move(payload));

                                       if (_running.load(std::memory_order_acquire)) {
                                           schedule_read();
                                       }
                                   });
        } else {
            // Default "raw": zero-copy read directly into target std::vector<uint8_t>
            auto payload = std::make_shared<std::vector<uint8_t>>(_max_bytes);
            stream.async_read_some(asio::buffer(*payload),
                                   [this, payload](const asio::error_code& ec, std::size_t bytes_transferred) mutable {
                                       if (ec) {
                                           handle_read_error(ec);
                                           return;
                                       }
                                       if (bytes_transferred > 0) {
                                           payload->resize(bytes_transferred);
                                           emit_packet(std::move(payload));
                                       }
                                       if (_running.load(std::memory_order_acquire)) {
                                           schedule_read();
                                       }
                                   });
        }
    }

    void schedule_read() {
        if (!_running.load(std::memory_order_acquire)) {
            return;
        }
        if (_serial_port) {
            dispatch_stream_read(*_serial_port);
        } else if (_raw_stream) {
            dispatch_stream_read(*_raw_stream);
        }
    }

    void emit_packet(std::shared_ptr<std::vector<uint8_t>> buf) {
        if (!buf || buf->empty()) {
            return;
        }
        const uint64_t timestamp_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        // Move the vector directly into DynamicBytes (zero-copy, owns its own memory)
        auto dyn_payload = std::make_shared<DynamicBytes>(std::move(*buf), timestamp_ns);
        auto pkt         = Packet::make<DynamicBytes>(std::move(dyn_payload), _type_name);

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

    std::shared_ptr<SrcPad> _src_pad;
    std::string             _device;
    std::string             _type_name;
    std::string             _framing;
    unsigned int            _baudrate;
    size_t                  _max_bytes;
    size_t                  _frame_size;
    uint8_t                 _delimiter;
    std::string             _parity;
    int                     _stop_bits;
    int                     _char_size;

    asio::io_context                   _io{1};  // Single-threaded reactor hint: eliminates internal mutex locking
    std::unique_ptr<asio::serial_port> _serial_port;
    std::unique_ptr<asio::posix::stream_descriptor> _raw_stream;
    asio::streambuf                                 _delim_buf{_max_bytes};

    std::atomic<bool> _running;
    std::thread       _worker;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    SerialSrc, "serialsrc", SOLIS_PLUGIN_API_VERSION_STR,
    "Asio-backed UART, USB-CDC, and raw character device byte stream source", "SOLIS Core Team",
    SOLIS_PROPERTY("device", "string", "/dev/ttyUSB0", "Device node path (/dev/ttyUSB0, /dev/ttyACM0, /dev/hidraw0)"),
    SOLIS_PROPERTY("baudrate", "int", "115200", "UART baudrate (set 0 for raw non-TTY char/USB devices)"),
    SOLIS_PROPERTY("framing", "string", "raw", "Framing mode: raw | fixed | delimiter"),
    SOLIS_PROPERTY("frame-size", "int", "64", "Exact byte count per packet when framing=fixed"),
    SOLIS_PROPERTY("delimiter", "string", "0x0A",
                   "Delimiter byte (hex 0x0A, decimal 10, or \\n/\\r/\\0) when framing=delimiter"),
    SOLIS_PROPERTY("max-bytes", "int", "4096", "Maximum read chunk or delimiter buffer size in bytes"),
    SOLIS_PROPERTY("parity", "string", "none", "UART parity: none | odd | even"),
    SOLIS_PROPERTY("stop-bits", "int", "1", "UART stop bits: 1 | 2"),
    SOLIS_PROPERTY("char-size", "int", "8", "UART data bits: 5..8"),
    SOLIS_PROPERTY("type", "string", "bytes.raw", "Output SOLIS TypeDescriptor string"))

}  // namespace solis

#pragma once

#include "hw_common.hpp"

#include <algorithm>
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <unordered_map>

namespace solis::hw {

class SerialBus {
 public:
    SerialBus() : _io(1) {}
    ~SerialBus() { close(); }

    SerialBus(const SerialBus&) = delete;
    SerialBus& operator=(const SerialBus&) = delete;

    asio::io_context& io() { return _io; }

    bool is_open() const { return (_serial && _serial->is_open()) || (_raw && _raw->is_open()); }

    bool open(const std::string& device, unsigned int baudrate, int flags, bool flush_rx, const char* plugin_name,
              std::string& err_msg, int& err_code, int char_size = 8, const std::string& parity = "none",
              int stop_bits = 1) {
        close();
        _io.restart();

        int fd = ::open(device.c_str(), flags);
        if (fd < 0) {
            err_code = errno;
            err_msg  = std::string(plugin_name) + ": failed to open '" + device + "': " + std::strerror(err_code);
            return false;
        }

        if (baudrate > 0) {
            asio::error_code ec;
            auto             port = std::make_unique<asio::serial_port>(_io);
            port->assign(fd, ec);
            if (ec) {
                ::close(fd);
                err_code = ec.value();
                err_msg  = std::string(plugin_name) + ": failed to assign '" + device + "': " + ec.message();
                return false;
            }

            port->set_option(asio::serial_port_base::baud_rate(baudrate), ec);
            if (ec) {
                err_code = ec.value();
                err_msg =
                    std::string(plugin_name) + ": invalid baudrate " + std::to_string(baudrate) + ": " + ec.message();
                return false;
            }

            port->set_option(asio::serial_port_base::character_size(static_cast<unsigned int>(char_size)), ec);

            asio::serial_port_base::parity::type p_type = asio::serial_port_base::parity::none;
            if (parity == "odd")
                p_type = asio::serial_port_base::parity::odd;
            else if (parity == "even")
                p_type = asio::serial_port_base::parity::even;
            port->set_option(asio::serial_port_base::parity(p_type), ec);

            asio::serial_port_base::stop_bits::type s_type = asio::serial_port_base::stop_bits::one;
            if (stop_bits == 2) s_type = asio::serial_port_base::stop_bits::two;
            port->set_option(asio::serial_port_base::stop_bits(s_type), ec);

            port->set_option(asio::serial_port_base::flow_control(asio::serial_port_base::flow_control::none), ec);

            if (flush_rx) {
                ::tcflush(port->native_handle(), TCIFLUSH);
            }

            _serial = std::move(port);
        } else {
            _raw = std::make_unique<asio::posix::stream_descriptor>(_io, fd);
        }

        err_code = 0;
        return true;
    }

    void cancel() {
        asio::error_code ec;
        if (_serial && _serial->is_open()) _serial->cancel(ec);
        if (_raw && _raw->is_open()) _raw->cancel(ec);
    }

    void close() {
        cancel();
        asio::error_code ec;
        if (_serial) {
            if (_serial->is_open()) _serial->close(ec);
            _serial.reset();
        }
        if (_raw) {
            if (_raw->is_open()) _raw->close(ec);
            _raw.reset();
        }
    }

    template <typename Fn>
    void with_stream(Fn&& fn) {
        if (_serial) {
            fn(*_serial);
        } else if (_raw) {
            fn(*_raw);
        }
    }

 private:
    asio::io_context                                _io;
    std::unique_ptr<asio::serial_port>              _serial;
    std::unique_ptr<asio::posix::stream_descriptor> _raw;
};

}  // namespace solis::hw

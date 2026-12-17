#define ASIO_STANDALONE
#include <asio.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <memory>
#include <string>
#include <sys/ioctl.h>
#include <thread>
#include <unistd.h>
#include <vector>

#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

namespace solis {

class I2CSrc : public Element {
 public:
    explicit I2CSrc(std::string name)
        : Element(std::move(name)),
          _device("/dev/i2c-1"),
          _addr(0x48),
          _reg(0x01),
          _read_len(1),
          _interval_ms(100),
          _type_name("sensor.i2c"),
          _fd(-1),
          _timer(_io),
          _running(false) {
        _src_pad = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        set_property("device", "/dev/i2c-1");
        set_property("bus", "-1");
        set_property("addr", "0x48");
        set_property("reg", "0x01");
        set_property("read-len", "1");
        set_property("interval-ms", "100");
        set_property("type", "sensor.i2c");
    }

    ~I2CSrc() override {
        stop_worker();
        close_device();
    }

    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "device") {
            _device = value;
        } else if (key == "bus") {
            int bus_num = std::stoi(value);
            if (bus_num >= 0) {
                _device = "/dev/i2c-" + std::to_string(bus_num);
            }
        } else if (key == "addr") {
            _addr = static_cast<uint16_t>(parse_int(value));
        } else if (key == "reg") {
            _reg = parse_int(value);
        } else if (key == "read-len") {
            _read_len = std::max<size_t>(1, std::stoull(value));
        } else if (key == "interval-ms") {
            _interval_ms = std::max<uint64_t>(1, std::stoull(value));
        } else if (key == "type") {
            _type_name = value.empty() ? "sensor.i2c" : value;
        }
    }

    bool on_state_change(State old_s, State new_s) override {
        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (_fd < 0 && !open_device()) {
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
    static int parse_int(const std::string& val) {
        if (val.empty()) {
            return 0;
        }
        // Automatically supports hex ("0x48") and decimal ("72", "-1")
        return std::stoi(val, nullptr, 0);
    }

    bool open_device() {
        _fd = ::open(_device.c_str(), O_RDWR | O_CLOEXEC);
        if (_fd < 0) {
            const int err = errno;
            post_message(MessageType::ERROR, "i2csrc: failed to open '" + _device + "': " + std::strerror(err), _device,
                         err);
            return false;
        }

        // Query adapter capabilities (raw I2C_RDWR vs SMBus-only)
        if (::ioctl(_fd, I2C_FUNCS, &_funcs) < 0) {
            _funcs = 0;
        }
        return true;
    }

    void close_device() {
        if (_fd >= 0) {
            ::close(_fd);
            _fd = -1;
        }
    }

    void start_worker() {
        _running.store(true, std::memory_order_release);
        _io.restart();
        schedule_poll();

        _worker = std::thread([this]() {
            _io.run();
            _running.store(false, std::memory_order_release);
        });
    }

    void stop_worker() {
        _running.store(false, std::memory_order_release);
        asio::error_code ec;
        _timer.cancel(ec);
        _io.stop();
        if (_worker.joinable()) {
            _worker.join();
        }
    }

    void schedule_poll() {
        if (!_running.load(std::memory_order_acquire)) {
            return;
        }
        _timer.expires_after(std::chrono::milliseconds(_interval_ms));
        _timer.async_wait([this](const asio::error_code& ec) {
            if (ec || !_running.load(std::memory_order_acquire)) {
                return;
            }
            if (read_and_emit()) {
                schedule_poll();
            }
        });
    }

    bool read_and_emit() {
        std::vector<uint8_t> rx_buf(_read_len, 0);

        if (_funcs & I2C_FUNC_I2C) {
            // Path A: Full I2C controller supporting atomic Repeated-Start I2C_RDWR
            uint8_t                    reg_byte = static_cast<uint8_t>(_reg & 0xFF);
            struct i2c_msg             msgs[2];
            struct i2c_rdwr_ioctl_data packet {};

            if (_reg >= 0) {
                msgs[0].addr  = _addr;
                msgs[0].flags = 0;
                msgs[0].len   = 1;
                msgs[0].buf   = &reg_byte;

                msgs[1].addr  = _addr;
                msgs[1].flags = I2C_M_RD;
                msgs[1].len   = static_cast<uint16_t>(_read_len);
                msgs[1].buf   = rx_buf.data();

                packet.msgs  = msgs;
                packet.nmsgs = 2;
            } else {
                msgs[0].addr  = _addr;
                msgs[0].flags = I2C_M_RD;
                msgs[0].len   = static_cast<uint16_t>(_read_len);
                msgs[0].buf   = rx_buf.data();

                packet.msgs  = msgs;
                packet.nmsgs = 1;
            }

            if (::ioctl(_fd, I2C_RDWR, &packet) < 0) {
                const int err = errno;
                post_message(MessageType::ERROR, "i2csrc: I2C_RDWR failed on '" + _device + "': " + std::strerror(err),
                             _device, err);
                return false;
            }
        } else {
            // Path B: SMBus-only adapter / i2c-stub fallback via I2C_SMBUS
            if (::ioctl(_fd, I2C_SLAVE, _addr) < 0) {
                const int err = errno;
                post_message(MessageType::ERROR, "i2csrc: I2C_SLAVE failed on '" + _device + "': " + std::strerror(err),
                             _device, err);
                return false;
            }

            union i2c_smbus_data        smbus_data {};
            struct i2c_smbus_ioctl_data args {};
            args.read_write = I2C_SMBUS_READ;
            args.command    = (_reg >= 0) ? static_cast<uint8_t>(_reg & 0xFF) : 0;
            args.data       = &smbus_data;

            if (_reg < 0 && _read_len == 1) {
                args.size = I2C_SMBUS_BYTE;
            } else if (_read_len == 1) {
                args.size = I2C_SMBUS_BYTE_DATA;
            } else if (_read_len == 2) {
                args.size = I2C_SMBUS_WORD_DATA;
            } else {
                const uint8_t block_len = static_cast<uint8_t>(std::min<size_t>(_read_len, I2C_SMBUS_BLOCK_MAX));
                smbus_data.block[0]     = block_len;
                args.size               = I2C_SMBUS_I2C_BLOCK_DATA;
            }

            if (::ioctl(_fd, I2C_SMBUS, &args) < 0) {
                const int err = errno;
                post_message(MessageType::ERROR, "i2csrc: I2C_SMBUS failed on '" + _device + "': " + std::strerror(err),
                             _device, err);
                return false;
            }

            if (args.size == I2C_SMBUS_BYTE || args.size == I2C_SMBUS_BYTE_DATA) {
                rx_buf[0] = smbus_data.byte;
            } else if (args.size == I2C_SMBUS_WORD_DATA) {
                rx_buf[0] = static_cast<uint8_t>(smbus_data.word & 0xFF);
                rx_buf[1] = static_cast<uint8_t>((smbus_data.word >> 8) & 0xFF);
            } else {
                const size_t n = std::min<size_t>(_read_len, smbus_data.block[0]);
                rx_buf.assign(smbus_data.block + 1, smbus_data.block + 1 + n);
            }
        }

        const uint64_t timestamp_ns = static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());

        auto dyn_payload = std::make_shared<solis::DynamicBytes>(std::move(rx_buf), timestamp_ns);
        auto pkt         = Packet::make<solis::DynamicBytes>(std::move(dyn_payload), _type_name);

        if (_src_pad) {
            _src_pad->push(std::move(pkt));
        }
        return true;
    }

    std::shared_ptr<SrcPad> _src_pad;
    std::string             _device;
    uint16_t                _addr;
    int                     _reg;
    size_t                  _read_len;
    uint64_t                _interval_ms;
    std::string             _type_name;

    int                _fd;
    asio::io_context   _io{1};
    unsigned long      _funcs{0};
    asio::steady_timer _timer;
    std::atomic<bool>  _running;
    std::thread        _worker;
};

}  // namespace solis

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    solis::I2CSrc, "i2csrc", SOLIS_PLUGIN_API_VERSION_STR, "Asio-paced Linux I2C master register/stream source",
    "SOLIS Core Team", SOLIS_PROPERTY("device", "string", "/dev/i2c-1", "I2C device node path (e.g., /dev/i2c-8)"),
    SOLIS_PROPERTY("bus", "int", "-1", "Optional I2C bus number shorthand (overrides device to /dev/i2c-<bus>)"),
    SOLIS_PROPERTY("addr", "string", "0x48", "7-bit I2C slave address (hex 0x48 or decimal 72)"),
    SOLIS_PROPERTY("reg", "string", "0x01", "Register address to read (-1 for direct read without register write)"),
    SOLIS_PROPERTY("read-len", "int", "1", "Number of bytes to read per transaction"),
    SOLIS_PROPERTY("interval-ms", "int", "100", "Polling interval in milliseconds"),
    SOLIS_PROPERTY("type", "string", "sensor.i2c", "Output SOLIS TypeDescriptor string"))

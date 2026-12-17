#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <memory>
#include <mutex>
#include <string>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"

namespace solis {

class I2CSink : public Element {
 public:
    explicit I2CSink(std::string name)
        : Element(std::move(name)), _device("/dev/i2c-1"), _addr(0x48), _reg(0x01), _fd(-1), _funcs(0) {
        add_sink_pad(std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                      [this](const solis::PacketPtr& pkt) { write_packet(pkt); }));

        set_property("device", "/dev/i2c-1");
        set_property("bus", "-1");
        set_property("addr", "0x48");
        set_property("reg", "0x01");
    }

    ~I2CSink() override { close_device(); }

    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "device") {
            _device = value;
        } else if (key == "bus") {
            int bus_num = std::stoi(value);
            if (bus_num >= 0) {
                _device = "/dev/i2c-" + std::to_string(bus_num);
            }
        } else if (key == "addr") {
            _addr = static_cast<uint16_t>(std::stoi(value, nullptr, 0));
        } else if (key == "reg") {
            _reg = std::stoi(value, nullptr, 0);
        }
    }

    bool on_state_change(State old_s, State new_s) override {
        if (new_s == State::SOLIS_READY || new_s == State::SOLIS_PLAYING) {
            if (_fd < 0 && !open_device()) {
                return false;
            }
        }
        if (new_s == State::SOLIS_NULL) {
            close_device();
        }
        return true;
    }

 private:
    bool open_device() {
        std::lock_guard<std::mutex> lock(_write_mutex);
        _fd = ::open(_device.c_str(), O_RDWR | O_CLOEXEC);
        if (_fd < 0) {
            const int err = errno;
            post_message(MessageType::ERROR, "i2csink: failed to open '" + _device + "': " + std::strerror(err),
                         _device, err);
            return false;
        }
        if (::ioctl(_fd, I2C_FUNCS, &_funcs) < 0) {
            _funcs = 0;
        }
        return true;
    }

    void close_device() {
        std::lock_guard<std::mutex> lock(_write_mutex);
        if (_fd >= 0) {
            ::close(_fd);
            _fd = -1;
        }
    }

    void write_packet(const solis::PacketPtr& pkt) {
        if (!pkt) return;
        auto dyn = pkt->get<solis::DynamicBytes>();
        if (!dyn || dyn->empty()) return;

        std::lock_guard<std::mutex> lock(_write_mutex);
        if (_fd < 0) return;

        if (_funcs & I2C_FUNC_I2C) {
            std::vector<uint8_t> tx_buf;
            if (_reg >= 0) {
                tx_buf.reserve(1 + dyn->size());
                tx_buf.push_back(static_cast<uint8_t>(_reg & 0xFF));
                tx_buf.insert(tx_buf.end(), dyn->bytes(), dyn->bytes() + dyn->size());
            } else {
                tx_buf.assign(dyn->bytes(), dyn->bytes() + dyn->size());
            }

            struct i2c_msg msg {};
            msg.addr  = _addr;
            msg.flags = 0;
            msg.len   = static_cast<uint16_t>(tx_buf.size());
            msg.buf   = tx_buf.data();

            struct i2c_rdwr_ioctl_data packet {};
            packet.msgs  = &msg;
            packet.nmsgs = 1;

            if (::ioctl(_fd, I2C_RDWR, &packet) < 0) {
                const int err = errno;
                post_message(MessageType::ERROR,
                             "i2csink: I2C_RDWR write failed on '" + _device + "': " + std::strerror(err), _device,
                             err);
            }
            return;
        }

        // SMBus fallback
        if (::ioctl(_fd, I2C_SLAVE, _addr) < 0) {
            const int err = errno;
            post_message(MessageType::ERROR, "i2csink: I2C_SLAVE failed on '" + _device + "': " + std::strerror(err),
                         _device, err);
            return;
        }

        union i2c_smbus_data        smbus_data {};
        struct i2c_smbus_ioctl_data args {};
        args.read_write = I2C_SMBUS_WRITE;
        args.command    = (_reg >= 0) ? static_cast<uint8_t>(_reg & 0xFF) : 0;
        args.data       = &smbus_data;

        if (_reg < 0 && dyn->size() == 1) {
            args.command = dyn->bytes()[0];
            args.size    = I2C_SMBUS_BYTE;
        } else if (dyn->size() == 1) {
            smbus_data.byte = dyn->bytes()[0];
            args.size       = I2C_SMBUS_BYTE_DATA;
        } else if (dyn->size() == 2) {
            smbus_data.word = static_cast<uint16_t>(dyn->bytes()[0]) | (static_cast<uint16_t>(dyn->bytes()[1]) << 8);
            args.size       = I2C_SMBUS_WORD_DATA;
        } else {
            const uint8_t block_len = static_cast<uint8_t>(std::min<size_t>(dyn->size(), I2C_SMBUS_BLOCK_MAX));
            smbus_data.block[0]     = block_len;
            std::memcpy(smbus_data.block + 1, dyn->bytes(), block_len);
            args.size = I2C_SMBUS_I2C_BLOCK_DATA;
        }

        if (::ioctl(_fd, I2C_SMBUS, &args) < 0) {
            const int err = errno;
            post_message(MessageType::ERROR,
                         "i2csink: I2C_SMBUS write failed on '" + _device + "': " + std::strerror(err), _device, err);
        }
    }

    std::string   _device;
    uint16_t      _addr;
    int           _reg;
    int           _fd;
    unsigned long _funcs;
    std::mutex    _write_mutex;
};

}  // namespace solis

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    solis::I2CSink, "i2csink", SOLIS_PLUGIN_API_VERSION_STR,
    "Writes SOLIS DynamicBytes packets to Linux I2C slave registers", "SOLIS Core Team",
    SOLIS_PROPERTY("device", "string", "/dev/i2c-1", "I2C device node path (e.g., /dev/i2c-8)"),
    SOLIS_PROPERTY("bus", "int", "-1", "Optional I2C bus number shorthand (overrides device to /dev/i2c-<bus>)"),
    SOLIS_PROPERTY("addr", "string", "0x48", "7-bit I2C slave address (hex 0x48 or decimal 72)"),
    SOLIS_PROPERTY("reg", "string", "0x01", "Target register address (-1 for raw write without register byte)"))

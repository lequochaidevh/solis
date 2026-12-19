#pragma once

#include "hw_common.hpp"

#include <algorithm>
#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <sys/ioctl.h>

namespace solis::hw {

class I2CBus {
 public:
    I2CBus()  = default;
    ~I2CBus() = default;

    I2CBus(const I2CBus&) = delete;
    I2CBus& operator=(const I2CBus&) = delete;

    static std::string normalize_device(const std::string& val) {
        if (val.empty()) {
            return "/dev/i2c-1";
        }
        const bool is_digits = std::all_of(val.begin(), val.end(), [](unsigned char c) { return std::isdigit(c); });
        return is_digits ? ("/dev/i2c-" + val) : val;
    }

    bool open(const std::string& device, std::string& err_out, int& err_code) {
        close();
        _device = normalize_device(device);

        const int fd = ::open(_device.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            err_code = errno;
            err_out  = "failed to open '" + _device + "': " + std::strerror(err_code);
            return false;
        }
        _fd.reset(fd);

        if (::ioctl(_fd.get(), I2C_FUNCS, &_funcs) < 0) {
            _funcs = 0;
        }

        err_code = 0;
        return true;
    }

    void close() {
        _fd.reset();
        _funcs           = 0;
        _last_smbus_addr = 0xFFFF;
    }

    bool is_open() const { return _fd.valid(); }

    bool read_bytes(uint16_t addr, int reg, uint8_t* dst, size_t len, std::string& err_out, int& err_code) {
        if (!_fd.valid() || !dst || len == 0) {
            err_code = EINVAL;
            err_out  = "invalid I2C read state or buffer";
            return false;
        }

        if (_funcs & I2C_FUNC_I2C) {
            uint8_t                    reg_byte = static_cast<uint8_t>(reg & 0xFF);
            struct i2c_msg             msgs[2]{};
            struct i2c_rdwr_ioctl_data packet {};

            if (reg >= 0) {
                msgs[0] = {addr, 0, 1, &reg_byte};
                msgs[1] = {addr, I2C_M_RD, static_cast<uint16_t>(len), dst};
                packet  = {msgs, 2};
            } else {
                msgs[0] = {addr, I2C_M_RD, static_cast<uint16_t>(len), dst};
                packet  = {msgs, 1};
            }

            if (::ioctl(_fd.get(), I2C_RDWR, &packet) < 0) {
                err_code = errno;
                err_out  = "I2C_RDWR read failed on '" + _device + "': " + std::strerror(err_code);
                return false;
            }
            return true;
        }

        if (!bind_smbus_addr(addr, err_out, err_code)) {
            return false;
        }

        if (len > I2C_SMBUS_BLOCK_MAX) {
            err_code = EMSGSIZE;
            err_out  = "SMBus read length exceeds 32 bytes on '" + _device + "'";
            return false;
        }

        union i2c_smbus_data        smbus_data {};
        struct i2c_smbus_ioctl_data args {};
        args.read_write = I2C_SMBUS_READ;
        args.command    = (reg >= 0) ? static_cast<uint8_t>(reg & 0xFF) : 0;
        args.data       = &smbus_data;

        if (reg < 0 && len == 1) {
            args.size = I2C_SMBUS_BYTE;
        } else if (len == 1) {
            args.size = I2C_SMBUS_BYTE_DATA;
        } else if (len == 2) {
            args.size = I2C_SMBUS_WORD_DATA;
        } else {
            smbus_data.block[0] = static_cast<uint8_t>(len);
            args.size           = I2C_SMBUS_I2C_BLOCK_DATA;
        }

        if (::ioctl(_fd.get(), I2C_SMBUS, &args) < 0) {
            err_code = errno;
            err_out  = "I2C_SMBUS read failed on '" + _device + "': " + std::strerror(err_code);
            return false;
        }

        if (args.size == I2C_SMBUS_BYTE || args.size == I2C_SMBUS_BYTE_DATA) {
            dst[0] = smbus_data.byte;
        } else if (args.size == I2C_SMBUS_WORD_DATA) {
            dst[0] = static_cast<uint8_t>(smbus_data.word & 0xFF);
            dst[1] = static_cast<uint8_t>((smbus_data.word >> 8) & 0xFF);
        } else {
            const size_t n = std::min<size_t>(len, smbus_data.block[0]);
            std::memcpy(dst, smbus_data.block + 1, n);
        }
        return true;
    }

    bool write_bytes(uint16_t addr, int reg, const uint8_t* src, size_t len, std::string& err_out, int& err_code) {
        if (!_fd.valid() || (!src && len > 0)) {
            err_code = EINVAL;
            err_out  = "invalid I2C write state or buffer";
            return false;
        }

        if (_funcs & I2C_FUNC_I2C) {
            constexpr size_t     kStackCap = 64;
            uint8_t              stack_buf[kStackCap];
            std::vector<uint8_t> heap_buf;

            uint8_t* tx_ptr = nullptr;
            size_t   tx_len = 0;

            if (reg >= 0) {
                tx_len = len + 1;
                if (tx_len <= kStackCap) {
                    tx_ptr = stack_buf;
                } else {
                    heap_buf.resize(tx_len);
                    tx_ptr = heap_buf.data();
                }
                tx_ptr[0] = static_cast<uint8_t>(reg & 0xFF);
                if (len > 0) {
                    std::memcpy(tx_ptr + 1, src, len);
                }
            } else {
                tx_ptr = const_cast<uint8_t*>(src);
                tx_len = len;
            }

            if (tx_len == 0) {
                return true;
            }

            struct i2c_msg msg {
                addr, 0, static_cast<uint16_t>(tx_len), tx_ptr
            };
            struct i2c_rdwr_ioctl_data packet {
                &msg, 1
            };

            if (::ioctl(_fd.get(), I2C_RDWR, &packet) < 0) {
                err_code = errno;
                err_out  = "I2C_RDWR write failed on '" + _device + "': " + std::strerror(err_code);
                return false;
            }
            return true;
        }

        if (!bind_smbus_addr(addr, err_out, err_code)) {
            return false;
        }

        if (len > I2C_SMBUS_BLOCK_MAX) {
            err_code = EMSGSIZE;
            err_out  = "SMBus write length exceeds 32 bytes on '" + _device + "'";
            return false;
        }

        union i2c_smbus_data        smbus_data {};
        struct i2c_smbus_ioctl_data args {};
        args.read_write = I2C_SMBUS_WRITE;
        args.command    = (reg >= 0) ? static_cast<uint8_t>(reg & 0xFF) : (len > 0 ? src[0] : 0);
        args.data       = &smbus_data;

        if (reg < 0 && len <= 1) {
            args.size = I2C_SMBUS_BYTE;
        } else if (len == 1) {
            smbus_data.byte = src[0];
            args.size       = I2C_SMBUS_BYTE_DATA;
        } else if (len == 2) {
            smbus_data.word = static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8);
            args.size       = I2C_SMBUS_WORD_DATA;
        } else {
            smbus_data.block[0] = static_cast<uint8_t>(len);
            std::memcpy(smbus_data.block + 1, src, len);
            args.size = I2C_SMBUS_I2C_BLOCK_DATA;
        }

        if (::ioctl(_fd.get(), I2C_SMBUS, &args) < 0) {
            err_code = errno;
            err_out  = "I2C_SMBUS write failed on '" + _device + "': " + std::strerror(err_code);
            return false;
        }
        return true;
    }

 private:
    bool bind_smbus_addr(uint16_t addr, std::string& err_out, int& err_code) {
        if (_last_smbus_addr == addr) {
            return true;
        }
        if (::ioctl(_fd.get(), I2C_SLAVE, addr) < 0) {
            err_code = errno;
            err_out  = "I2C_SLAVE failed on '" + _device + "': " + std::strerror(err_code);
            return false;
        }
        _last_smbus_addr = addr;
        return true;
    }

    std::string   _device{"/dev/i2c-1"};
    uint16_t      _last_smbus_addr{0xFFFF};
    FdGuard       _fd;
    unsigned long _funcs{0};
};

}  // namespace solis::hw

#pragma once

#include "hw_common.hpp"

#include <algorithm>
#include <fcntl.h>
#include <linux/spi/spidev.h>
#include <sys/ioctl.h>
#include <unordered_map>

namespace solis::hw {

class SPIBus {
 public:
    struct SlaveConfig {
        uint8_t  cs{0};
        uint8_t  mode{0};
        uint8_t  bits{8};
        uint32_t speed_hz{1000000};
    };

    SPIBus()  = default;
    ~SPIBus() = default;

    SPIBus(const SPIBus&) = delete;
    SPIBus& operator=(const SPIBus&) = delete;

    // Normalizes "0", "/dev/spidev0", or "/dev/spidev0.0" -> "/dev/spidev0."
    static std::string normalize_bus_prefix(const std::string& val) {
        if (val.empty()) {
            return "/dev/spidev0.";
        }
        const bool is_digits = std::all_of(val.begin(), val.end(), [](unsigned char c) { return std::isdigit(c); });
        if (is_digits) {
            return "/dev/spidev" + val + ".";
        }
        const size_t dot = val.find('.');
        if (dot != std::string::npos) {
            return val.substr(0, dot + 1);
        }
        return val + ".";
    }

    bool open_slave(const std::string& bus_device, const SlaveConfig& cfg, std::string& err_out, int& err_code) {
        const std::string prefix   = normalize_bus_prefix(bus_device);
        const std::string dev_path = prefix + std::to_string(cfg.cs);

        const int fd = ::open(dev_path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) {
            err_code = errno;
            err_out  = "failed to open '" + dev_path + "': " + std::strerror(err_code);
            return false;
        }

        auto& handle = _slaves[cfg.cs];
        handle.fd.reset(fd);
        handle.cfg  = cfg;
        handle.path = dev_path;

        if (::ioctl(handle.fd.get(), SPI_IOC_WR_MODE, &handle.cfg.mode) < 0) {
            err_code = errno;
            err_out  = "SPI_IOC_WR_MODE failed on '" + dev_path + "': " + std::strerror(err_code);
            _slaves.erase(cfg.cs);
            return false;
        }

        if (::ioctl(handle.fd.get(), SPI_IOC_WR_BITS_PER_WORD, &handle.cfg.bits) < 0) {
            err_code = errno;
            err_out  = "SPI_IOC_WR_BITS_PER_WORD failed on '" + dev_path + "': " + std::strerror(err_code);
            _slaves.erase(cfg.cs);
            return false;
        }

        if (::ioctl(handle.fd.get(), SPI_IOC_WR_MAX_SPEED_HZ, &handle.cfg.speed_hz) < 0) {
            err_code = errno;
            err_out  = "SPI_IOC_WR_MAX_SPEED_HZ failed on '" + dev_path + "': " + std::strerror(err_code);
            _slaves.erase(cfg.cs);
            return false;
        }

        err_code = 0;
        return true;
    }

    void close_all() { _slaves.clear(); }

    bool has_slaves() const { return !_slaves.empty(); }

    bool transfer(uint8_t cs, const uint8_t* tx_buf, uint8_t* rx_buf, size_t len, std::string& err_out, int& err_code) {
        const auto it = _slaves.find(cs);
        if (it == _slaves.end() || !it->second.fd.valid() || len == 0) {
            err_code = EINVAL;
            err_out  = "invalid SPI slave CS=" + std::to_string(cs) + " or zero length";
            return false;
        }

        const auto&             handle = it->second;
        struct spi_ioc_transfer tr {};
        tr.tx_buf        = reinterpret_cast<uintptr_t>(tx_buf);
        tr.rx_buf        = reinterpret_cast<uintptr_t>(rx_buf);
        tr.len           = static_cast<uint32_t>(len);
        tr.speed_hz      = handle.cfg.speed_hz;
        tr.bits_per_word = handle.cfg.bits;
        tr.delay_usecs   = 0;

        if (::ioctl(handle.fd.get(), SPI_IOC_MESSAGE(1), &tr) < 0) {
            err_code = errno;
            err_out  = "SPI_IOC_MESSAGE failed on '" + handle.path + "': " + std::strerror(err_code);
            return false;
        }

        err_code = 0;
        return true;
    }

 private:
    struct SlaveHandle {
        FdGuard     fd;
        SlaveConfig cfg;
        std::string path;
    };

    std::unordered_map<uint8_t, SlaveHandle> _slaves;
};

}  // namespace solis::hw

#pragma once

#include <cstdint>
#include <unistd.h>

namespace solis {

// RAII wrapper for OS file descriptors (files, devices, DMA-BUF, sockets, memfd)
struct SharedFd {
    int      fd{-1};
    uint64_t meta_size{0};
    uint64_t origin_timestamp_ns{0};

    SharedFd() = default;
    explicit SharedFd(int raw_fd, uint64_t size = 0, uint64_t ts_ns = 0)
        : fd(raw_fd), meta_size(size), origin_timestamp_ns(ts_ns) {}

    ~SharedFd() {
        if (fd >= 0) {
            close(fd);
        }
    }

    SharedFd(const SharedFd&) = delete;
    SharedFd& operator=(const SharedFd&) = delete;

    SharedFd(SharedFd&& other) noexcept
        : fd(other.fd), meta_size(other.meta_size), origin_timestamp_ns(other.origin_timestamp_ns) {
        other.fd = -1;
    }

    SharedFd& operator=(SharedFd&& other) noexcept {
        if (this != &other) {
            if (fd >= 0) close(fd);
            fd                  = other.fd;
            meta_size           = other.meta_size;
            origin_timestamp_ns = other.origin_timestamp_ns;
            other.fd            = -1;
        }
        return *this;
    }
};

}  // namespace solis

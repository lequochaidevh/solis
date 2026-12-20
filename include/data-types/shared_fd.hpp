#pragma once

#include <cstdint>
#include <unistd.h>

namespace solis {

// RAII wrapper for a transferred OS file descriptor (DMA-BUF, file, socket, etc.)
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

namespace ipc {

    constexpr uint32_t kSolisUnixFdMagic   = 0x534C4644;  // "SLFD"
    constexpr uint8_t  kSolisUnixFdVersion = 1;
    constexpr size_t   kMaxTypeNameLen     = 128;

    struct SolisUnixFdMsg {
        uint32_t magic;
        uint8_t  version;
        uint8_t  reserved[1];
        uint16_t type_len;
        uint64_t meta_size;
        uint64_t timestamp_ns;
        char     type_name[kMaxTypeNameLen];
    };

    static_assert(sizeof(SolisUnixFdMsg) == 152, "Unexpected padding in SolisUnixFdMsg");

}  // namespace ipc
}  // namespace solis

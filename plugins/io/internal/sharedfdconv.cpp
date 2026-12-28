#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "shared_fd.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <string>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

namespace solis {

class SharedFdConv : public Element {
 public:
    explicit SharedFdConv(std::string name)
        : Element(std::move(name)), _direction("auto"), _out_type(""), _max_bytes(4096), _offset(0), _seal(true) {
        _src_pad = std::make_shared<SrcPad>("src", TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        add_sink_pad(std::make_shared<SinkPad>("sink", TypeDescriptor("any"), this,
                                               [this](const PacketPtr& pkt) { on_packet(pkt); }));

        set_property("direction", "auto");
        set_property("type", "");
        set_property("max-bytes", "4096");
        set_property("offset", "0");
        set_property("seal", "true");
    }

 protected:
    solis::PropertyError on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "direction") {
            _direction = value.empty() ? "auto" : value;
            return solis::PropertyError::Success;
        } else if (key == "type") {
            _out_type = value;
            return solis::PropertyError::Success;
        } else if (key == "max-bytes") {
            try {
                size_t sz = std::stoull(value);
                if (sz > 0) {
                    _max_bytes = sz;
                    return solis::PropertyError::Success;
                }
            } catch (...) {
            }
        } else if (key == "offset") {
            try {
                long long off = std::stoll(value);
                if (off >= 0) {
                    _offset = static_cast<off_t>(off);
                    return solis::PropertyError::Success;
                }
            } catch (...) {
            }
        } else if (key == "seal") {
            _seal = (value == "true" || value == "1");
            return solis::PropertyError::Success;
        }
        return solis::PropertyError::UnkownKey;
    }

 private:
    void on_packet(const PacketPtr& pkt) {
        if (!pkt || !pkt->has_data() || !_src_pad) return;

        const bool is_fd_packet = (pkt->size_bytes() == sizeof(SharedFd)) &&
                                  (pkt->type().name == "ipc.fd" || pkt->type().name.rfind("fd.", 0) == 0 ||
                                   pkt->type().name.rfind("ipc.", 0) == 0);

        // Direction 1: SharedFd -> DynamicBytes
        if (is_fd_packet) {
            if (_direction == "to-fd") return;
            if (auto sfd = pkt->get<SharedFd>()) {
                convert_fd_to_bytes(*sfd);
            }
            return;
        }

        // Direction 2: DynamicBytes / std::string -> SharedFd (sealed memfd)
        if (_direction == "to-bytes") return;
        convert_bytes_to_fd(pkt);
    }

    void convert_fd_to_bytes(const SharedFd& sfd) {
        if (sfd.fd < 0) {
            post_message(MessageType::WARNING, "sharedfdconv: invalid SharedFd (< 0)");
            return;
        }

        const size_t to_read =
            (sfd.meta_size > 0 && sfd.meta_size < _max_bytes) ? static_cast<size_t>(sfd.meta_size) : _max_bytes;

        std::vector<uint8_t> buf(to_read);
        const ssize_t        n = ::pread(sfd.fd, buf.data(), to_read, _offset);
        if (n < 0) {
            const int err = errno;
            post_message(MessageType::ERROR, "sharedfdconv: pread failed: " + std::string(std::strerror(err)), "", err);
            return;
        }
        if (n == 0) return;

        buf.resize(static_cast<size_t>(n));

        uint64_t ts_ns = sfd.origin_timestamp_ns;
        if (ts_ns == 0) {
            ts_ns = now_ns();
        }

        const std::string& target_type = _out_type.empty() ? "bytes.raw" : _out_type;
        if (target_type == "text/plain") {
            auto str_payload = std::make_shared<std::string>(reinterpret_cast<const char*>(buf.data()), buf.size());
            _src_pad->push(Packet::make<std::string>(std::move(str_payload), "text/plain"));
        } else {
            auto dyn = std::make_shared<DynamicBytes>(std::move(buf), ts_ns);
            _src_pad->push(Packet::make<DynamicBytes>(std::move(dyn), target_type));
        }
    }

    void convert_bytes_to_fd(const PacketPtr& pkt) {
        const uint8_t*                      ptr = nullptr;
        size_t                              len = 0;
        std::shared_ptr<const DynamicBytes> dyn_keep;
        std::shared_ptr<const std::string>  str_keep;

        if (pkt->type().name == "text/plain") {
            str_keep = pkt->get<std::string>();
            if (str_keep && !str_keep->empty()) {
                ptr = reinterpret_cast<const uint8_t*>(str_keep->data());
                len = str_keep->size();
            }
        } else {
            dyn_keep = pkt->get<DynamicBytes>();
            if (dyn_keep && !dyn_keep->empty()) {
                ptr = dyn_keep->bytes();
                len = dyn_keep->size();
            }
        }

        if (!ptr || len == 0) return;

        const unsigned int mfd_flags = MFD_CLOEXEC | (_seal ? MFD_ALLOW_SEALING : 0U);
        int                fd        = ::memfd_create("solis_ufd", mfd_flags);
        if (fd < 0) {
            const int err = errno;
            post_message(MessageType::ERROR, "sharedfdconv: memfd_create failed: " + std::string(std::strerror(err)),
                         "", err);
            return;
        }

        // Hybrid path: single write() for small payloads (<64KB), mmap+memcpy for large payloads
        constexpr size_t kMmapThreshold = 65536;
        if (len < kMmapThreshold) {
            size_t written = 0;
            while (written < len) {
                const ssize_t w = ::write(fd, ptr + written, len - written);
                if (w < 0) {
                    if (errno == EINTR) continue;
                    const int err = errno;
                    ::close(fd);
                    post_message(MessageType::ERROR,
                                 "sharedfdconv: write to memfd failed: " + std::string(std::strerror(err)), "", err);
                    return;
                }
                written += static_cast<size_t>(w);
            }
        } else {
            if (::ftruncate(fd, static_cast<off_t>(len)) < 0) {
                const int err = errno;
                ::close(fd);
                post_message(MessageType::ERROR, "sharedfdconv: ftruncate failed: " + std::string(std::strerror(err)),
                             "", err);
                return;
            }

            void* dst = ::mmap(nullptr, len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
            if (dst == MAP_FAILED) {
                const int err = errno;
                ::close(fd);
                post_message(MessageType::ERROR, "sharedfdconv: mmap failed: " + std::string(std::strerror(err)), "",
                             err);
                return;
            }

            std::memcpy(dst, ptr, len);
            ::munmap(dst, len);
        }

        if (_seal) {
            ::fcntl(fd, F_ADD_SEALS, F_SEAL_SHRINK | F_SEAL_GROW | F_SEAL_WRITE | F_SEAL_SEAL);
        }

        const uint64_t     ts_ns       = (pkt->timestamp_ns() > 0) ? pkt->timestamp_ns() : now_ns();
        const std::string& target_type = _out_type.empty() ? "ipc.fd" : _out_type;
        auto               sfd         = std::make_shared<SharedFd>(fd, static_cast<uint64_t>(len), ts_ns);
        _src_pad->push(Packet::make<SharedFd>(std::move(sfd), target_type));
    }

    static uint64_t now_ns() {
        return static_cast<uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count());
    }

    std::shared_ptr<SrcPad> _src_pad;
    std::string             _direction;
    std::string             _out_type;
    size_t                  _max_bytes;
    off_t                   _offset;
    bool                    _seal;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    SharedFdConv, "sharedfdconv", SOLIS_PLUGIN_API_VERSION_STR,
    "Bidirectional zero-copy converter between SharedFd and DynamicBytes/string", "SOLIS Core Team",
    SOLIS_PROPERTY("direction", "string", "auto", "Conversion direction: auto | to-bytes | to-fd"),
    SOLIS_PROPERTY("type", "string", "", "Output TypeDescriptor (defaults to bytes.raw or ipc.fd)"),
    SOLIS_PROPERTY("max-bytes", "int", "4096", "Maximum bytes to read when converting SharedFd -> DynamicBytes"),
    SOLIS_PROPERTY("offset", "int", "0", "Byte offset for pread() when converting SharedFd -> DynamicBytes"),
    SOLIS_PROPERTY("seal", "bool", "true", "Seal memfd read-only (F_SEAL_WRITE) when converting -> SharedFd"))

}  // namespace solis

#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "shared_fd.hpp"

#include <atomic>
#include <cerrno>
#include <cstring>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

namespace {

class ScopedFd {
 public:
    ScopedFd() = default;
    explicit ScopedFd(int fd) noexcept : _fd(fd) {}
    ~ScopedFd() { reset(); }

    ScopedFd(const ScopedFd&) = delete;
    ScopedFd& operator=(const ScopedFd&) = delete;

    void reset(int new_fd = -1) noexcept {
        if (_fd >= 0) {
            ::close(_fd);
        }
        _fd = new_fd;
    }

    int  get() const noexcept { return _fd; }
    bool valid() const noexcept { return _fd >= 0; }

 private:
    int _fd{-1};
};

}  // namespace

class USockFdSrc : public solis::Element {
 public:
    explicit USockFdSrc(std::string name) : Element(std::move(name)) {
        _src_pad = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(_src_pad);
        (void*)set_property("socket-path", "/tmp/solis_unixfd.sock");
    }

    ~USockFdSrc() override { stop_receiver(); }

 protected:
    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "socket-path") {
            _socket_path = value;
            return solis::Result::Ok;
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if (new_s == solis::State::SOLIS_PLAYING && !_running.load(std::memory_order_acquire)) {
            if (_socket_path.size() >= sizeof(sockaddr_un::sun_path)) {
                post_message(solis::MessageType::ERROR, "usockfdsrc: socket-path too long: " + _socket_path,
                             _socket_path, ENAMETOOLONG);
                return solis::Result::DeviceOpenFailed;
            }
            int efd = ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
            if (efd < 0) {
                const int err = errno;
                post_message(solis::MessageType::ERROR,
                             "usockfdsrc: eventfd failed: " + std::string(std::strerror(err)), _socket_path, err);
                return solis::Result::DeviceOpenFailed;
            }
            _stop_efd.reset(efd);
            _running.store(true, std::memory_order_release);
            _rx_thread = std::thread(&USockFdSrc::receive_loop, this);
        } else if (new_s < solis::State::SOLIS_PLAYING && _running.load(std::memory_order_acquire)) {
            stop_receiver();
        }
        return solis::Result::Ok;
    }

 private:
    void stop_receiver() {
        if (!_running.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        if (_stop_efd.valid()) {
            const uint64_t wake = 1;
            const ssize_t  wr   = ::write(_stop_efd.get(), &wake, sizeof(wake));
            (void)wr;
        }
        if (_rx_thread.joinable()) {
            _rx_thread.join();
        }
        _stop_efd.reset();
    }

    bool connect_to_sink(ScopedFd& sock) {
        if (sock.valid()) return true;

        int fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (fd < 0) return false;

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, _socket_path.data(), _socket_path.size());

        if (::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            ::close(fd);
            return false;
        }

        sock.reset(fd);
        return true;
    }

    bool wait_interruptible(int fd, short events, int timeout_ms) {
        struct pollfd pfds[2]{};
        pfds[0].fd     = _stop_efd.get();
        pfds[0].events = POLLIN;
        nfds_t nfds    = 1;

        if (fd >= 0) {
            pfds[1].fd     = fd;
            pfds[1].events = events;
            nfds           = 2;
        }

        const int ret = ::poll(pfds, nfds, timeout_ms);
        if (ret < 0) {
            return errno == EINTR;
        }
        if (pfds[0].revents & POLLIN) {
            return false;  // Stop requested
        }
        return true;
    }

    void receive_loop() {
        ScopedFd sock;

        while (_running.load(std::memory_order_acquire)) {
            if (!connect_to_sink(sock)) {
                if (!wait_interruptible(-1, 0, 50)) break;
                continue;
            }

            if (!wait_interruptible(sock.get(), POLLIN, -1)) {
                break;
            }

            solis::ipc::SolisUnixFdMsg frame{};
            struct iovec               iov {};
            iov.iov_base = &frame;
            iov.iov_len  = sizeof(frame);

            char cmsg_buf[CMSG_SPACE(sizeof(int) * 4)];
            std::memset(cmsg_buf, 0, sizeof(cmsg_buf));

            struct msghdr msg {};
            msg.msg_iov        = &iov;
            msg.msg_iovlen     = 1;
            msg.msg_control    = cmsg_buf;
            msg.msg_controllen = sizeof(cmsg_buf);

            const ssize_t n = ::recvmsg(sock.get(), &msg, MSG_CMSG_CLOEXEC);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                sock.reset();
                continue;
            }

            // Extract first FD and close any unexpected extra FDs to prevent FD leaks
            int received_fd = -1;
            for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg != nullptr; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
                if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS &&
                    cmsg->cmsg_len >= CMSG_LEN(sizeof(int))) {
                    const size_t data_bytes = cmsg->cmsg_len - CMSG_LEN(0);
                    const size_t fd_count   = data_bytes / sizeof(int);
                    const auto*  fds        = reinterpret_cast<const int*>(CMSG_DATA(cmsg));
                    for (size_t i = 0; i < fd_count; ++i) {
                        if (received_fd < 0 && !(msg.msg_flags & MSG_CTRUNC)) {
                            received_fd = fds[i];
                        } else if (fds[i] >= 0) {
                            ::close(fds[i]);
                        }
                    }
                }
            }

            if (received_fd < 0) continue;

            if (static_cast<size_t>(n) != sizeof(frame) || frame.magic != solis::ipc::kSolisUnixFdMagic ||
                frame.version != solis::ipc::kSolisUnixFdVersion || frame.type_len > solis::ipc::kMaxTypeNameLen) {
                ::close(received_fd);
                continue;
            }

            std::string type_name(frame.type_name, frame.type_len);
            auto        shared_fd = std::make_shared<solis::SharedFd>(received_fd, frame.meta_size, frame.timestamp_ns);
            auto        pkt       = solis::Packet::make<solis::SharedFd>(std::move(shared_fd), type_name);

            if (_src_pad) {
                _src_pad->push(std::move(pkt));
            }
        }
    }

    std::shared_ptr<solis::SrcPad> _src_pad;
    std::string                    _socket_path{"/tmp/solis_unixfd.sock"};
    ScopedFd                       _stop_efd;
    std::atomic<bool>              _running{false};
    std::thread                    _rx_thread;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    USockFdSrc, "usockfdsrc", SOLIS_PLUGIN_API_VERSION_STR,
    "Receives OS file descriptors via Unix Domain Socket (SCM_RIGHTS) as RAII SharedFd packets", "SOLIS Core Team",
    SOLIS_PROPERTY("socket-path", "string", "/tmp/solis_unixfd.sock", "Unix domain socket path"))

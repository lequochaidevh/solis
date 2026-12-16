#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "unixfd_protocol.hpp"

#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>

class UnixFdSocketSrc : public solis::Element {
 public:
    explicit UnixFdSocketSrc(std::string name) : Element(std::move(name)) {
        add_src_pad(std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this));
        set_property("socket-path", "/tmp/solis_unixfd.sock");
    }

    ~UnixFdSocketSrc() override {
        stop_receiver();
        close_socket();
    }

 protected:
    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "socket-path" || key == "socket_path") {
            _socket_path = value;
        }
    }

    bool on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if (new_s == solis::State::SOLIS_PLAYING && !_running) {
            {
                std::lock_guard<std::mutex> lock(_mtx);
                _running = true;
            }
            _rx_thread = std::thread(&UnixFdSocketSrc::receive_loop, this);
        } else if (new_s < solis::State::SOLIS_PLAYING && _running) {
            stop_receiver();
            close_socket();
        }
        return true;
    }

 private:
    void stop_receiver() {
        {
            std::lock_guard<std::mutex> lock(_mtx);
            if (!_running) return;
            _running = false;
        }
        if (_rx_thread.joinable()) {
            _rx_thread.join();
        }
    }

    void close_socket() {
        if (_sock_fd >= 0) {
            close(_sock_fd);
            _sock_fd = -1;
        }
    }

    bool connect_to_sink() {
        if (_sock_fd >= 0) return true;

        int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
        if (fd < 0) return false;

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, _socket_path.c_str(), sizeof(addr.sun_path) - 1);

        if (connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            close(fd);
            return false;
        }

        _sock_fd = fd;
        return true;
    }

    void receive_loop() {
        while (_running.load(std::memory_order_acquire)) {
            if (!connect_to_sink()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }

            struct pollfd pfd {};
            pfd.fd     = _sock_fd;
            pfd.events = POLLIN;

            int ret = poll(&pfd, 1, 50);
            if (ret < 0) {
                if (errno == EINTR) continue;
                close_socket();
                continue;
            }
            if (ret == 0) continue;

            solis::ipc::SolisUnixFdMsg frame{};
            struct iovec               iov {};
            iov.iov_base = &frame;
            iov.iov_len  = sizeof(frame);

            char cmsg_buf[CMSG_SPACE(sizeof(int))];
            std::memset(cmsg_buf, 0, sizeof(cmsg_buf));

            struct msghdr msg {};
            msg.msg_iov        = &iov;
            msg.msg_iovlen     = 1;
            msg.msg_control    = cmsg_buf;
            msg.msg_controllen = sizeof(cmsg_buf);

            ssize_t n = recvmsg(_sock_fd, &msg, MSG_CMSG_CLOEXEC);
            if (n <= 0) {
                if (n < 0 && errno == EINTR) continue;
                close_socket();
                continue;
            }

            int received_fd = -1;
            for (struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg); cmsg != nullptr; cmsg = CMSG_NXTHDR(&msg, cmsg)) {
                if (cmsg->cmsg_level == SOL_SOCKET && cmsg->cmsg_type == SCM_RIGHTS) {
                    std::memcpy(&received_fd, CMSG_DATA(cmsg), sizeof(int));
                    break;
                }
            }

            if (received_fd < 0) continue;

            if (static_cast<size_t>(n) != sizeof(frame) || frame.magic != solis::ipc::kSolisUnixFdMagic ||
                frame.version != solis::ipc::kSolisUnixFdVersion) {
                close(received_fd);
                continue;
            }

            std::string type_name(frame.type_name, frame.type_len);
            auto        shared_fd = std::make_shared<solis::SharedFd>(received_fd, frame.meta_size, frame.timestamp_ns);
            auto        pkt       = solis::Packet::make<solis::SharedFd>(std::move(shared_fd), type_name);

            if (auto src = get_src_pad("src")) {
                src->push(pkt);
            }
        }
    }

    std::string       _socket_path{"/tmp/solis_unixfd.sock"};
    std::mutex        _mtx;
    std::atomic<bool> _running{false};
    std::thread       _rx_thread;
    int               _sock_fd{-1};
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    UnixFdSocketSrc, "unixfdsocketsrc", SOLIS_PLUGIN_API_VERSION_STR,
    "Receives OS file descriptors via Unix Domain Socket (SCM_RIGHTS) as RAII SharedFd packets", "SOLIS Core Team",
    SOLIS_PROPERTY("socket-path", "string", "\"/tmp/solis_unixfd.sock\"", "Unix domain socket path"))
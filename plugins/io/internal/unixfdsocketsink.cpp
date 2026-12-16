#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "unixfd_protocol.hpp"

#include <cerrno>
#include <cstring>
#include <mutex>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

class UnixFdSocketSink : public solis::Element {
 public:
    explicit UnixFdSocketSink(std::string name) : Element(std::move(name)) {
        set_property("socket-path", "/tmp/solis_unixfd.sock");

        auto sink = std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                     [this](const solis::PacketPtr& pkt) { send_fd(pkt); });
        add_sink_pad(sink);
    }

    ~UnixFdSocketSink() override { close_sockets(); }

 protected:
    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "socket-path" || key == "socket_path") {
            _socket_path = value;
        }
    }

    bool on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if ((new_s == solis::State::SOLIS_READY || new_s == solis::State::SOLIS_PLAYING) && _listen_fd < 0) {
            return open_socket();
        }
        if (new_s == solis::State::SOLIS_NULL) {
            close_sockets();
        }
        return true;
    }

 private:
    bool open_socket() {
        std::lock_guard<std::mutex> lock(_mtx);
        close_sockets_unlocked();

        _listen_fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (_listen_fd < 0) {
            post_message(solis::MessageType::ERROR, "AF_UNIX socket failed: " + std::string(strerror(errno)));
            return false;
        }

        unlink(_socket_path.c_str());

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::strncpy(addr.sun_path, _socket_path.c_str(), sizeof(addr.sun_path) - 1);

        if (bind(_listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 || listen(_listen_fd, 1) < 0) {
            post_message(solis::MessageType::ERROR,
                         "Failed to bind/listen Unix socket " + _socket_path + ": " + strerror(errno));
            close_sockets_unlocked();
            return false;
        }
        return true;
    }

    void close_sockets() {
        std::lock_guard<std::mutex> lock(_mtx);
        close_sockets_unlocked();
    }

    void close_sockets_unlocked() {
        if (_client_fd >= 0) {
            close(_client_fd);
            _client_fd = -1;
        }
        if (_listen_fd >= 0) {
            close(_listen_fd);
            _listen_fd = -1;
            unlink(_socket_path.c_str());
        }
    }

    void send_fd(const solis::PacketPtr& pkt) {
        if (!pkt || !pkt->has_data()) return;

        std::lock_guard<std::mutex> lock(_mtx);
        if (_listen_fd < 0) return;

        if (_client_fd < 0) {
            int cfd = accept4(_listen_fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (cfd < 0) return;
            _client_fd = cfd;
        }

        int      target_fd = -1;
        uint64_t meta_size = 0;

        if (pkt->size_bytes() == sizeof(solis::SharedFd)) {
            if (auto sfd = pkt->get<solis::SharedFd>()) {
                target_fd = sfd->fd;
                meta_size = sfd->meta_size;
            }
        } else if (pkt->size_bytes() == sizeof(int)) {
            if (auto raw_fd = pkt->get<int>()) {
                target_fd = *raw_fd;
            }
        }

        if (target_fd < 0) {
            post_message(solis::MessageType::WARNING, "unixfdsocketsink received invalid or non-fd packet");
            return;
        }

        const std::string& type_name = pkt->type().name;
        if (type_name.size() >= solis::ipc::kMaxTypeNameLen) {
            post_message(solis::MessageType::WARNING, "Type name too long for Unix FD message");
            return;
        }

        solis::ipc::SolisUnixFdMsg frame{};
        frame.magic        = solis::ipc::kSolisUnixFdMagic;
        frame.version      = solis::ipc::kSolisUnixFdVersion;
        frame.type_len     = static_cast<uint16_t>(type_name.size());
        frame.meta_size    = meta_size;
        frame.timestamp_ns = pkt->timestamp_ns();
        std::memcpy(frame.type_name, type_name.data(), type_name.size());

        struct iovec iov {};
        iov.iov_base = &frame;
        iov.iov_len  = sizeof(frame);

        char cmsg_buf[CMSG_SPACE(sizeof(int))];
        std::memset(cmsg_buf, 0, sizeof(cmsg_buf));

        struct msghdr msg {};
        msg.msg_iov        = &iov;
        msg.msg_iovlen     = 1;
        msg.msg_control    = cmsg_buf;
        msg.msg_controllen = sizeof(cmsg_buf);

        struct cmsghdr* cmsg = CMSG_FIRSTHDR(&msg);
        cmsg->cmsg_level     = SOL_SOCKET;
        cmsg->cmsg_type      = SCM_RIGHTS;
        cmsg->cmsg_len       = CMSG_LEN(sizeof(int));
        std::memcpy(CMSG_DATA(cmsg), &target_fd, sizeof(int));

        if (sendmsg(_client_fd, &msg, MSG_NOSIGNAL) < 0) {
            if (errno != EAGAIN && errno != EWOULDBLOCK) {
                close(_client_fd);
                _client_fd = -1;
            }
        }
    }

    std::string _socket_path{"/tmp/solis_unixfd.sock"};
    std::mutex  _mtx;
    int         _listen_fd{-1};
    int         _client_fd{-1};
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    UnixFdSocketSink, "unixfdsocketsink", SOLIS_PLUGIN_API_VERSION_STR,
    "Passes OS file descriptors (DMA-BUF, file, socket) over Unix Domain Socket via SCM_RIGHTS", "SOLIS Core Team",
    SOLIS_PROPERTY("socket-path", "string", "\"/tmp/solis_unixfd.sock\"", "Unix domain socket path"))

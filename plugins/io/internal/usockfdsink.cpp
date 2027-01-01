#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "shared_fd.hpp"

#include <algorithm>
#include <poll.h>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <vector>

class USockFdSink : public solis::Element {
 public:
    explicit USockFdSink(std::string name) : Element(std::move(name)) {
        (void*)set_property("socket-path", "/tmp/solis_unixfd.sock");

        add_sink_pad(std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                      [this](const solis::PacketPtr& pkt) { send_fd(pkt); }));
    }

    ~USockFdSink() override { close_sockets(); }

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
        if ((new_s == solis::State::SOLIS_READY || new_s == solis::State::SOLIS_PLAYING) && _listen_fd < 0) {
            return open_socket() ? solis::Result::Ok : solis::Result::DeviceOpenFailed;
        }
        if (new_s == solis::State::SOLIS_NULL) {
            close_sockets();
        }
        return solis::Result::Ok;
    }

 private:
    bool open_socket() {
        std::lock_guard<std::mutex> lock(_mtx);
        close_sockets_unlocked();

        if (_socket_path.size() >= sizeof(sockaddr_un::sun_path)) {
            post_message(solis::MessageType::ERROR, "usockfdsink: socket-path too long: " + _socket_path, _socket_path,
                         ENAMETOOLONG);
            return false;
        }

        _listen_fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (_listen_fd < 0) {
            const int err = errno;
            post_message(solis::MessageType::ERROR,
                         "usockfdsink: AF_UNIX socket failed: " + std::string(std::strerror(err)), _socket_path, err);
            return false;
        }

        ::unlink(_socket_path.c_str());

        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        std::memcpy(addr.sun_path, _socket_path.data(), _socket_path.size());

        if (::bind(_listen_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0 || ::listen(_listen_fd, 16) < 0) {
            const int err = errno;
            post_message(solis::MessageType::ERROR,
                         "usockfdsink: failed to bind/listen " + _socket_path + ": " + std::strerror(err), _socket_path,
                         err);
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
        for (int cfd : _client_fds) {
            if (cfd >= 0) ::close(cfd);
        }
        _client_fds.clear();

        if (_listen_fd >= 0) {
            ::close(_listen_fd);
            _listen_fd = -1;
            ::unlink(_socket_path.c_str());
        }
    }

    void accept_pending_clients_unlocked() {
        while (true) {
            int cfd = ::accept4(_listen_fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
            if (cfd < 0) break;  // EAGAIN / EWOULDBLOCK: no more pending clients
            _client_fds.push_back(cfd);
            post_message(solis::MessageType::INFO,
                         "usockfdsink: client connected (fd=" + std::to_string(cfd) +
                             ", active=" + std::to_string(_client_fds.size()) + ")",
                         _socket_path);
        }
    }

    void prune_disconnected_clients_unlocked() {
        if (_client_fds.empty()) return;

        std::vector<struct pollfd> pfds(_client_fds.size());
        for (size_t i = 0; i < _client_fds.size(); ++i) {
            pfds[i].fd     = _client_fds[i];
            pfds[i].events = POLLRDHUP;
        }

        if (::poll(pfds.data(), pfds.size(), 0) <= 0) return;

        size_t disconnected = 0;
        for (size_t i = 0; i < pfds.size(); ++i) {
            if (pfds[i].revents & (POLLHUP | POLLERR | POLLNVAL | POLLRDHUP)) {
                ::close(_client_fds[i]);
                _client_fds[i] = -1;
                ++disconnected;
            }
        }

        if (disconnected > 0) {
            _client_fds.erase(std::remove(_client_fds.begin(), _client_fds.end(), -1), _client_fds.end());
            post_message(solis::MessageType::INFO,
                         "usockfdsink: " + std::to_string(disconnected) +
                             " client(s) disconnected (active=" + std::to_string(_client_fds.size()) + ")",
                         _socket_path);
        }
    }

    void send_fd(const solis::PacketPtr& pkt) {
        if (!pkt || !pkt->has_data()) return;

        int      target_fd = -1;
        uint64_t meta_size = 0;
        uint64_t ts_ns     = pkt->timestamp_ns();

        if (auto sfd = pkt->get<solis::SharedFd>()) {
            target_fd = sfd->fd;
            meta_size = sfd->meta_size;
            if (sfd->origin_timestamp_ns > 0) {
                ts_ns = sfd->origin_timestamp_ns;
            }
        } else if (pkt->size_bytes() == sizeof(int)) {
            if (auto raw_fd = pkt->get<int>()) {
                target_fd = *raw_fd;
            }
        }

        if (target_fd < 0) {
            post_message(solis::MessageType::WARNING, "usockfdsink received invalid or non-fd packet");
            return;
        }

        const std::string& type_name = pkt->type().name;
        if (type_name.size() > solis::ipc::kMaxTypeNameLen) {
            post_message(solis::MessageType::WARNING, "Type name too long for Unix FD message");
            return;
        }

        std::lock_guard<std::mutex> lock(_mtx);
        if (_listen_fd < 0) return;

        accept_pending_clients_unlocked();
        prune_disconnected_clients_unlocked();
        if (_client_fds.empty()) return;

        solis::ipc::SolisUnixFdMsg frame{};
        frame.magic        = solis::ipc::kSolisUnixFdMagic;
        frame.version      = solis::ipc::kSolisUnixFdVersion;
        frame.type_len     = static_cast<uint16_t>(type_name.size());
        frame.meta_size    = meta_size;
        frame.timestamp_ns = ts_ns;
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

        // Broadcast FD to all connected clients and prune disconnected ones
        for (auto it = _client_fds.begin(); it != _client_fds.end();) {
            if (::sendmsg(*it, &msg, MSG_NOSIGNAL) < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                ::close(*it);
                it = _client_fds.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::string      _socket_path{"/tmp/solis_unixfd.sock"};
    std::mutex       _mtx;
    int              _listen_fd{-1};
    std::vector<int> _client_fds;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    USockFdSink, "usockfdsink", SOLIS_PLUGIN_API_VERSION_STR,
    "Broadcasts OS file descriptors (DMA-BUF, memfd, file) to multiple clients over AF_UNIX via SCM_RIGHTS",
    "SOLIS Core Team", SOLIS_PROPERTY("socket-path", "string", "/tmp/solis_unixfd.sock", "Unix domain socket path"))

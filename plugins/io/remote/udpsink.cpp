// plugins/io-net/udpsink.cpp
#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/log.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "udp_protocol.hpp"

#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
#include <thread>

class UdpSink : public solis::Element {
 public:
    explicit UdpSink(std::string name) : Element(std::move(name)) {
        (void*)set_property("host", "127.0.0.1");
        (void*)set_property("port", "5000");

        auto sink = std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                     [this](const solis::PacketPtr& pkt) { send_packet(pkt); });
        add_sink_pad(sink);
    }

    ~UdpSink() override { close_socket(); }

 protected:
    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "host") {
            _host = value;
            return solis::Result::Ok;
        } else if (key == "port") {
            try {
                int p = std::stoi(value);
                if (p > 0 && p <= 65535) {
                    _port = static_cast<uint16_t>(p);
                    return solis::Result::Ok;
                }
            } catch (...) {
            }
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if ((new_s == solis::State::SOLIS_READY || new_s == solis::State::SOLIS_PLAYING) && _sock_fd < 0) {
            return open_socket() ? solis::Result::Ok : solis::Result::DeviceOpenFailed;
        }
        if (new_s == solis::State::SOLIS_NULL) {
            close_socket();
        }
        return solis::Result::Ok;
    }

 private:
    bool open_socket() {
        std::lock_guard<std::mutex> lock(_sock_mtx);
        close_socket_unlocked();

        struct addrinfo hints {};
        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_protocol = IPPROTO_UDP;

        struct addrinfo*  res      = nullptr;
        const std::string port_str = std::to_string(_port);
        if (getaddrinfo(_host.c_str(), port_str.c_str(), &hints, &res) != 0 || !res) {
            post_message(solis::MessageType::ERROR, "Failed to resolve UDP host: " + _host);
            return false;
        }

        _sock_fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (_sock_fd < 0) {
            freeaddrinfo(res);
            post_message(solis::MessageType::ERROR, "Failed to create UDP socket");
            return false;
        }

        if (connect(_sock_fd, res->ai_addr, res->ai_addrlen) < 0) {
            freeaddrinfo(res);
            close_socket_unlocked();
            post_message(solis::MessageType::ERROR, "Failed to connect UDP socket to " + _host + ":" + port_str);
            return false;
        }

        freeaddrinfo(res);
        return true;
    }

    void close_socket() {
        std::lock_guard<std::mutex> lock(_sock_mtx);
        close_socket_unlocked();
    }

    void close_socket_unlocked() {
        if (_sock_fd >= 0) {
            close(_sock_fd);
            _sock_fd = -1;
        }
    }

    void send_packet(const solis::PacketPtr& pkt) {
        if (!pkt) {
            return;
        }

        std::lock_guard<std::mutex> lock(_sock_mtx);
        if (_sock_fd < 0) {
            return;
        }

        const std::string& type_name = pkt->type().name;
        if (type_name.size() > UINT16_MAX) {
            post_message(solis::MessageType::WARNING, "Type name exceeds 65535 bytes; dropping packet");
            return;
        }

        const void* payload_ptr  = nullptr;
        size_t      payload_size = 0;
        uint8_t     flags        = 0;

        std::shared_ptr<const std::string>         str_keepalive;
        std::shared_ptr<const solis::DynamicBytes> dyn_keepalive;
        std::shared_ptr<const uint8_t>             raw_keepalive;

        if (pkt->has_data()) {
            const bool is_str = (type_name == "text" || type_name == "text/plain" || type_name == "string" ||
                                 type_name.rfind("text.", 0) == 0);
            if (is_str) {
                flags         = 1;
                str_keepalive = pkt->get<std::string>();
                if (str_keepalive) {
                    payload_ptr  = str_keepalive->data();
                    payload_size = str_keepalive->size();
                }
            } else if (pkt->size_bytes() == sizeof(solis::DynamicBytes) &&
                       (dyn_keepalive = pkt->get<solis::DynamicBytes>()) != nullptr &&
                       dyn_keepalive->bytes() != nullptr) {
                payload_ptr  = dyn_keepalive->bytes();
                payload_size = dyn_keepalive->size();
            } else {
                raw_keepalive = pkt->get<uint8_t>();
                payload_ptr   = raw_keepalive.get();
                payload_size  = pkt->size_bytes();
            }
        }

        const size_t total_frame_size = sizeof(solis::net::SolisUdpHeader) + type_name.size() + payload_size;
        if (total_frame_size > solis::net::kMaxUdpDatagramSize) {
            post_message(solis::MessageType::WARNING, "UDP datagram size (" + std::to_string(total_frame_size) +
                                                          ") exceeds 65507-byte IPv4 limit; dropping packet");
            return;
        }

        solis::net::SolisUdpHeader hdr{};
        hdr.magic         = solis::net::host_to_be32(solis::net::kSolisUdpMagic);
        hdr.version       = solis::net::kSolisUdpVersion;
        hdr.flags         = flags;
        hdr.type_name_len = solis::net::host_to_be16(static_cast<uint16_t>(type_name.size()));
        hdr.type_id       = solis::net::host_to_be64(pkt->type().id);
        hdr.timestamp_ns  = solis::net::host_to_be64(pkt->timestamp_ns());
        hdr.payload_size  = solis::net::host_to_be32(static_cast<uint32_t>(payload_size));
        hdr.reserved      = 0;

        struct iovec iov[3];
        int          iov_cnt = 2;

        iov[0].iov_base = &hdr;
        iov[0].iov_len  = sizeof(hdr);

        iov[1].iov_base = const_cast<char*>(type_name.data());
        iov[1].iov_len  = type_name.size();

        if (payload_ptr && payload_size > 0) {
            iov[2].iov_base = const_cast<void*>(payload_ptr);
            iov[2].iov_len  = payload_size;
            iov_cnt         = 3;
        }

        if (writev(_sock_fd, iov, iov_cnt) < 0) {
            post_message(solis::MessageType::WARNING, "UDP writev failed: " + std::string(strerror(errno)));
        }
    }

    std::string _host{"127.0.0.1"};
    uint16_t    _port{5000};
    std::mutex  _sock_mtx;
    int         _sock_fd{-1};
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(UdpSink, "udpsink", SOLIS_PLUGIN_API_VERSION_STR,
                               "Sends SOLIS packets over UDP using zero-copy scatter-gather framing", "SOLIS Core Team",
                               SOLIS_PROPERTY("host", "string", "\"127.0.0.1\"",
                                              "Destination IPv4 address or hostname"),
                               SOLIS_PROPERTY("port", "int", "5000", "Destination UDP port (1-65535)"))

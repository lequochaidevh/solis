// plugins/io-net/udpsrc.cpp
#include "core/bus.hpp"
#include "core/element.hpp"
#include "core/log.hpp"
#include "core/packet.hpp"
#include "core/pad.hpp"
#include "plugin/plugin_abi.hpp"
#include "udp_protocol.hpp"

#include <arpa/inet.h>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <mutex>
#include <poll.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include <vector>

class UdpSrc : public solis::Element {
 public:
    explicit UdpSrc(std::string name) : Element(std::move(name)) {
        add_src_pad(std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this));

        (void*)set_property("address", "0.0.0.0");
        (void*)set_property("port", "5000");
        (void*)set_property("reuse-addr", "true");
        (void*)set_property("rcvbuf-size", "2097152");
    }

    ~UdpSrc() override {
        stop_receiver();
        close_socket();
    }

 protected:
    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "address" || key == "host") {
            _address = value;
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
        } else if (key == "reuse-addr" || key == "reuse_addr") {
            _reuse_addr = (value == "true" || value == "1");
            return solis::Result::Ok;
        } else if (key == "rcvbuf-size" || key == "rcvbuf_size") {
            try {
                int sz = std::stoi(value);
                if (sz > 0) {
                    _rcvbuf_size = sz;
                    return solis::Result::Ok;
                }
            } catch (...) {
            }
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(solis::State old_s, solis::State new_s) override {
        if ((new_s == solis::State::SOLIS_READY || new_s == solis::State::SOLIS_PLAYING) && _sock_fd < 0) {
            if (!open_and_bind_socket()) {
                return solis::Result::DeviceOpenFailed;
            }
        }
        if (new_s == solis::State::SOLIS_PLAYING && !_running) {
            {
                std::lock_guard<std::mutex> lock(_mtx);
                _running = true;
            }
            _rx_thread = std::thread(&UdpSrc::receive_loop, this);
        } else if (old_s == solis::State::SOLIS_PLAYING && new_s == solis::State::SOLIS_PAUSED) {
            stop_receiver();
        } else if (new_s == solis::State::SOLIS_NULL) {
            stop_receiver();
            close_socket();
        }
        return solis::Result::Ok;
    }

 private:
    bool open_and_bind_socket() {
        close_socket();

        _sock_fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, IPPROTO_UDP);
        if (_sock_fd < 0) {
            post_message(solis::MessageType::ERROR, "Failed to create UDP receiver socket");
            return false;
        }

        if (_reuse_addr) {
            int opt = 1;
            setsockopt(_sock_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));
#ifdef SO_REUSEPORT
            setsockopt(_sock_fd, SOL_SOCKET, SO_REUSEPORT, &opt, sizeof(opt));
#endif
        }

        if (_rcvbuf_size > 0) {
            setsockopt(_sock_fd, SOL_SOCKET, SO_RCVBUF, &_rcvbuf_size, sizeof(_rcvbuf_size));
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port   = htons(_port);
        if (inet_pton(AF_INET, _address.c_str(), &addr.sin_addr) <= 0) {
            close_socket();
            post_message(solis::MessageType::ERROR, "Invalid bind IPv4 address: " + _address);
            return false;
        }

        if (bind(_sock_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
            const std::string err = strerror(errno);
            close_socket();
            post_message(solis::MessageType::ERROR,
                         "Failed to bind UDP socket on " + _address + ":" + std::to_string(_port) + " (" + err + ")");
            return false;
        }

        return true;
    }

    void close_socket() {
        if (_sock_fd >= 0) {
            close(_sock_fd);
            _sock_fd = -1;
        }
    }

    void stop_receiver() {
        {
            std::lock_guard<std::mutex> lock(_mtx);
            if (!_running) {
                return;
            }
            _running = false;
        }
        if (_rx_thread.joinable()) {
            _rx_thread.join();
        }
    }

    void receive_loop() {
        std::vector<uint8_t> rx_buf(solis::net::kMaxUdpDatagramSize);

        struct pollfd pfd {};
        pfd.fd     = _sock_fd;
        pfd.events = POLLIN;

        while (_running.load(std::memory_order_acquire)) {
            int ret = poll(&pfd, 1, 50);
            if (ret < 0) {
                if (errno == EINTR) continue;
                post_message(solis::MessageType::ERROR, "UDP poll() error: " + std::string(strerror(errno)));
                break;
            }
            if (ret == 0 || !(pfd.revents & POLLIN)) {
                continue;
            }

            while (_running.load(std::memory_order_acquire)) {
                ssize_t n = recv(_sock_fd, rx_buf.data(), rx_buf.size(), 0);
                if (n < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    post_message(solis::MessageType::WARNING, "UDP recv() error: " + std::string(strerror(errno)));
                    break;
                }

                if (static_cast<size_t>(n) < sizeof(solis::net::SolisUdpHeader)) {
                    continue;
                }

                solis::net::SolisUdpHeader hdr{};
                std::memcpy(&hdr, rx_buf.data(), sizeof(hdr));

                if (solis::net::be32_to_host(hdr.magic) != solis::net::kSolisUdpMagic ||
                    hdr.version != solis::net::kSolisUdpVersion) {
                    continue;
                }

                const uint16_t type_len      = solis::net::be16_to_host(hdr.type_name_len);
                const uint32_t payload_size  = solis::net::be32_to_host(hdr.payload_size);
                const size_t   expected_size = sizeof(solis::net::SolisUdpHeader) + type_len + payload_size;

                if (static_cast<size_t>(n) != expected_size) {
                    post_message(solis::MessageType::WARNING, "Truncated or malformed SOLIS UDP datagram dropped");
                    continue;
                }

                const char* type_ptr =
                    reinterpret_cast<const char*>(rx_buf.data() + sizeof(solis::net::SolisUdpHeader));
                std::string type_name(type_ptr, type_len);

                const uint8_t* payload_ptr  = rx_buf.data() + sizeof(solis::net::SolisUdpHeader) + type_len;
                const uint64_t timestamp_ns = solis::net::be64_to_host(hdr.timestamp_ns);

                solis::PacketPtr pkt;
                if (hdr.flags & 1) {
                    auto str_payload =
                        std::make_shared<std::string>(reinterpret_cast<const char*>(payload_ptr), payload_size);
                    pkt = solis::Packet::make<std::string>(std::move(str_payload), type_name);
                } else {
                    auto dyn_payload = std::make_shared<solis::DynamicBytes>(payload_ptr, payload_size, timestamp_ns);
                    pkt              = solis::Packet::make<solis::DynamicBytes>(std::move(dyn_payload), type_name);
                }

                if (auto src = get_src_pad("src")) {
                    src->push(pkt);
                }
            }
        }
    }

    std::string       _address{"0.0.0.0"};
    uint16_t          _port{5000};
    bool              _reuse_addr{true};
    int               _rcvbuf_size{2 * 1024 * 1024};
    int               _sock_fd{-1};
    std::mutex        _mtx;
    std::atomic<bool> _running{false};
    std::thread       _rx_thread;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(UdpSrc, "udpsrc", SOLIS_PLUGIN_API_VERSION_STR,
                               "Receives SOLIS packets over UDP and pushes zero-copy payloads downstream",
                               "SOLIS Core Team",
                               SOLIS_PROPERTY("address", "string", "\"0.0.0.0\"",
                                              "Local IPv4 interface address to bind to"),
                               SOLIS_PROPERTY("port", "int", "5000", "Local UDP port to listen on (1-65535)"),
                               SOLIS_PROPERTY("reuse-addr", "bool", "true", "Enable SO_REUSEADDR and SO_REUSEPORT"),
                               SOLIS_PROPERTY("rcvbuf-size", "int", "2097152", "Socket SO_RCVBUF size in bytes"))

#include "bus.hpp"
#include "element.hpp"
#include "packet.hpp"
#include "pad.hpp"
#include "shared_fd.hpp"
#include "plugin/plugin_abi.hpp"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <iostream>
#include <string>
#include <unistd.h>
#include <vector>

class UniversalFdSink : public solis::Element {
 public:
    explicit UniversalFdSink(std::string name) : Element(std::move(name)) {
        set_property("location", "");
        set_property("max-bytes", "4096");

        auto sink = std::make_shared<solis::SinkPad>("sink", solis::TypeDescriptor("any"), this,
                                                     [this](const solis::PacketPtr& pkt) { consume_fd(pkt); });
        add_sink_pad(sink);
    }

 protected:
    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "location") {
            _location = value;
        } else if (key == "max-bytes" || key == "max_bytes") {
            try {
                size_t sz = std::stoull(value);
                if (sz > 0) _max_bytes = sz;
            } catch (...) {
            }
        }
    }

 private:
    void consume_fd(const solis::PacketPtr& pkt) {
        if (!pkt || !pkt->has_data() || pkt->size_bytes() != sizeof(solis::SharedFd)) return;

        auto sfd = pkt->get<solis::SharedFd>();
        if (!sfd || sfd->fd < 0) return;

        size_t to_read =
            (sfd->meta_size > 0 && sfd->meta_size < _max_bytes) ? static_cast<size_t>(sfd->meta_size) : _max_bytes;

        std::vector<char> buf(to_read + 1, '\0');
        ssize_t           n = pread(sfd->fd, buf.data(), to_read, 0);
        if (n <= 0) return;

        if (!_location.empty()) {
            int out_fd = open(_location.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
            if (out_fd < 0) {
                post_message(solis::MessageType::ERROR,
                             "universalfdsink failed to open '" + _location + "': " + strerror(errno));
                return;
            }
            ssize_t written = write(out_fd, buf.data(), static_cast<size_t>(n));
            (void)written;
            close(out_fd);
        } else {
            std::cout << "[FD=" << sfd->fd << "] " << std::string(buf.data(), n) << std::flush;
            if (buf[n - 1] != '\n') std::cout << '\n';
        }
    }

    std::string _location;
    size_t      _max_bytes{4096};
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    UniversalFdSink, "universalfdsink", SOLIS_PLUGIN_API_VERSION_STR,
    "Universal sink reading data from incoming SharedFd packets via pread() to stdout or location", "SOLIS Core Team",
    SOLIS_PROPERTY("location", "string", "\"\"", "Destination file path (prints to stdout if empty)"),
    SOLIS_PROPERTY("max-bytes", "int", "4096", "Maximum bytes to read per FD"))

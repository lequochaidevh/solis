#include "bus.hpp"
#include "element.hpp"
#include "packet.hpp"
#include "pad.hpp"
#include "shared_fd.hpp"
#include "plugin/plugin_abi.hpp"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <mutex>
#include <sys/stat.h>
#include <thread>
#include <unistd.h>

class UniversalFdSrc : public solis::Element {
 public:
    explicit UniversalFdSrc(std::string name) : Element(std::move(name)) {
        add_src_pad(std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this));

        set_property("location", "");
        set_property("mode", "ro");
        set_property("interval-ms", "1000");
        set_property("loop", "false");
    }

    ~UniversalFdSrc() override { stop_worker(); }

 protected:
    void on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "location") {
            _location = value;
        } else if (key == "mode") {
            _mode = value;
        } else if (key == "interval-ms" || key == "interval_ms") {
            try {
                int ms = std::stoi(value);
                if (ms > 0) _interval_ms = ms;
            } catch (...) {
            }
        } else if (key == "loop") {
            _loop = (value == "true" || value == "1");
        }
    }

    bool on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if (new_s == solis::State::SOLIS_PLAYING && !_running) {
            if (_location.empty()) {
                post_message(solis::MessageType::ERROR, "unifdopensrc: location property is empty");
                return false;
            }
            {
                std::lock_guard<std::mutex> lock(_mtx);
                _running = true;
            }
            _worker = std::thread(&UniversalFdSrc::run_loop, this);
        } else if (new_s < solis::State::SOLIS_PLAYING && _running) {
            stop_worker();
        }
        return true;
    }

 private:
    int parse_open_flags() const {
        if (_mode == "rw") return O_RDWR | O_CLOEXEC;
        if (_mode == "wo") return O_WRONLY | O_CLOEXEC;
        return O_RDONLY | O_CLOEXEC;
    }

    void stop_worker() {
        {
            std::lock_guard<std::mutex> lock(_mtx);
            if (!_running) return;
            _running = false;
        }
        if (_worker.joinable()) {
            _worker.join();
        }
    }

    void run_loop() {
        auto      src   = get_src_pad("src");
        const int flags = parse_open_flags();

        do {
            int fd = open(_location.c_str(), flags);
            if (fd < 0) {
                post_message(solis::MessageType::ERROR,
                             "unifdopensrc failed to open '" + _location + "': " + strerror(errno));
                break;
            }

            struct stat st {};
            uint64_t file_size = (fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) ? static_cast<uint64_t>(st.st_size) : 0;

            auto sfd = std::make_shared<solis::SharedFd>(fd, file_size);
            auto pkt = solis::Packet::make<solis::SharedFd>(std::move(sfd), "ipc.fd");
            if (src) {
                src->push(pkt);
            }

            if (!_loop) break;

            int remaining_ms = _interval_ms;
            while (remaining_ms > 0 && _running.load(std::memory_order_acquire)) {
                int step = (remaining_ms > 50) ? 50 : remaining_ms;
                std::this_thread::sleep_for(std::chrono::milliseconds(step));
                remaining_ms -= step;
            }
        } while (_running.load(std::memory_order_acquire));

        _running.store(false, std::memory_order_release);
    }

    std::string       _location;
    std::string       _mode{"ro"};
    int               _interval_ms{1000};
    bool              _loop{false};
    std::mutex        _mtx;
    std::atomic<bool> _running{false};
    std::thread       _worker;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    UniversalFdSrc, "universalfdsrc", SOLIS_PLUGIN_API_VERSION_STR,
    "Universal source opening any filesystem or device path into an OS file descriptor (SharedFd)", "SOLIS Core Team",
    SOLIS_PROPERTY("location", "string", "\"\"", "File or device path to open"),
    SOLIS_PROPERTY("mode", "string", "\"ro\"", "Open flags mode: ro (O_RDONLY), rw (O_RDWR), wo (O_WRONLY)"),
    SOLIS_PROPERTY("interval-ms", "int", "1000", "Repeat interval in ms when loop=true"),
    SOLIS_PROPERTY("loop", "bool", "false", "Continuously re-open and push FD"))

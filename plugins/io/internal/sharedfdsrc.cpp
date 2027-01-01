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

class SharedFdSrc : public solis::Element {
 public:
    explicit SharedFdSrc(std::string name) : Element(std::move(name)) {
        _src_pad = std::make_shared<solis::SrcPad>("src", solis::TypeDescriptor("any"), this);
        add_src_pad(_src_pad);

        (void*)set_property("location", "");
        (void*)set_property("mode", "ro");
        (void*)set_property("interval-ms", "1000");
        (void*)set_property("loop", "false");
    }

    ~SharedFdSrc() override { stop_worker(); }

 protected:
    solis::Result on_property_changed(const std::string& key, const std::string& value) override {
        if (key == "location") {
            _location = value;
            return solis::Result::Ok;
        } else if (key == "mode") {
            _mode = value;
            return solis::Result::Ok;
        } else if (key == "interval-ms") {
            try {
                int ms = std::stoi(value);
                if (ms > 0) {
                    _interval_ms = ms;
                    return solis::Result::Ok;
                }
            } catch (...) {
            }
        } else if (key == "loop") {
            _loop = (value == "true" || value == "1");
            return solis::Result::Ok;
        }
        return solis::Result::UnknownKey;
    }

    solis::Result on_state_change(solis::State old_s, solis::State new_s) override {
        (void)old_s;
        if (new_s == solis::State::SOLIS_PLAYING && !_running.load(std::memory_order_acquire)) {
            if (_location.empty()) {
                post_message(solis::MessageType::ERROR, "sharedfdsrc: location property is empty");
                return solis::Result::DataLoadFailed;
            }
            {
                std::lock_guard<std::mutex> lock(_mtx);
                _running.store(true, std::memory_order_release);
            }
            _worker = std::thread(&SharedFdSrc::run_loop, this);
        } else if (new_s < solis::State::SOLIS_PLAYING && _running.load(std::memory_order_acquire)) {
            stop_worker();
        }
        return solis::Result::Ok;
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
            if (!_running.exchange(false, std::memory_order_acq_rel)) return;
        }
        _cv.notify_all();
        if (_worker.joinable()) {
            _worker.join();
        }
    }

    void run_loop() {
        const int flags = parse_open_flags();

        while (_running.load(std::memory_order_acquire)) {
            int fd = ::open(_location.c_str(), flags);
            if (fd < 0) {
                const int err = errno;
                post_message(solis::MessageType::ERROR,
                             "sharedfdsrc failed to open '" + _location + "': " + std::strerror(err), _location, err);
                break;
            }

            struct stat    st {};
            const uint64_t file_size =
                (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode)) ? static_cast<uint64_t>(st.st_size) : 0;

            auto sfd = std::make_shared<solis::SharedFd>(fd, file_size);
            auto pkt = solis::Packet::make<solis::SharedFd>(std::move(sfd), "ipc.fd");
            if (_src_pad) {
                _src_pad->push(std::move(pkt));
            }

            if (!_loop) break;

            std::unique_lock<std::mutex> lock(_mtx);
            _cv.wait_for(lock, std::chrono::milliseconds(_interval_ms),
                         [this]() { return !_running.load(std::memory_order_acquire); });
        }

        _running.store(false, std::memory_order_release);
    }

    std::shared_ptr<solis::SrcPad> _src_pad;
    std::string                    _location;
    std::string                    _mode{"ro"};
    int                            _interval_ms{1000};
    bool                           _loop{false};
    std::mutex                     _mtx;
    std::condition_variable        _cv;
    std::atomic<bool>              _running{false};
    std::thread                    _worker;
};

SOLIS_DEFINE_PLUGIN_WITH_PROPS(
    SharedFdSrc, "sharedfdsrc", SOLIS_PLUGIN_API_VERSION_STR,
    "Universal source opening any filesystem or device path into an OS file descriptor (SharedFd)", "SOLIS Core Team",
    SOLIS_PROPERTY("location", "string", "\"\"", "File or device path to open"),
    SOLIS_PROPERTY("mode", "string", "\"ro\"", "Open flags mode: ro (O_RDONLY), rw (O_RDWR), wo (O_WRONLY)"),
    SOLIS_PROPERTY("interval-ms", "int", "1000", "Repeat interval in ms when loop=true"),
    SOLIS_PROPERTY("loop", "bool", "false", "Continuously re-open and push FD"))

#pragma once
#define ASIO_STANDALONE
#include <asio.hpp>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <functional>
#include <nlohmann/json.hpp>
#include <sstream>
#include <string>
#include <thread>
#include <unistd.h>
#include <unordered_map>
#include <vector>
#include <termios.h>
namespace solis::hw {

using FieldMap = std::unordered_map<std::string, double>;

class FdGuard {
 public:
    FdGuard() = default;
    explicit FdGuard(int fd) : _fd(fd) {}
    ~FdGuard() { reset(); }

    FdGuard(const FdGuard&) = delete;
    FdGuard& operator=(const FdGuard&) = delete;

    void reset(int new_fd = -1) {
        if (_fd >= 0) {
            ::close(_fd);
        }
        _fd = new_fd;
    }

    int  get() const { return _fd; }
    bool valid() const { return _fd >= 0; }

 private:
    int _fd{-1};
};

inline bool parse_int(const std::string& val, int& out) {
    if (val.empty()) {
        return false;
    }
    try {
        size_t idx    = 0;
        int    parsed = std::stoi(val, &idx, 0);
        if (idx != val.size()) {
            return false;
        }
        out = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

inline bool parse_hex_bytes(const std::string& hex_str, std::vector<uint8_t>& out) {
    out.clear();
    std::string cleaned = hex_str;
    for (char& c : cleaned) {
        if (c == ',' || c == ':') c = ' ';
    }
    std::stringstream ss(cleaned);
    std::string       tok;
    while (ss >> tok) {
        if (tok.size() > 2 && tok[0] == '0' && (tok[1] == 'x' || tok[1] == 'X')) {
            tok = tok.substr(2);
        }
        int val = 0;
        try {
            size_t idx = 0;
            val        = std::stoi(tok, &idx, 16);
            if (idx != tok.size() || val < 0 || val > 0xFF) {
                out.clear();
                return false;
            }
        } catch (...) {
            out.clear();
            return false;
        }
        out.push_back(static_cast<uint8_t>(val));
    }
    return true;
}

inline bool json_get_int(const nlohmann::json& obj, const char* key, int& out) {
    if (!obj.contains(key)) {
        return false;
    }
    const auto& v = obj[key];
    if (v.is_number_integer()) {
        out = v.get<int>();
        return true;
    }
    if (v.is_string()) {
        return parse_int(v.get<std::string>(), out);
    }
    return false;
}

inline bool load_protocol_json(const std::string& location, const char* plugin_name, nlohmann::json& out_json,
                               std::string& err_msg, int& err_code) {
    if (location.empty()) {
        err_code = EINVAL;
        err_msg  = std::string(plugin_name) + ": 'location' property is required";
        return false;
    }

    std::ifstream ifs(location);
    if (!ifs.is_open()) {
        err_code = errno;
        err_msg  = std::string(plugin_name) + ": failed to open '" + location + "': " + std::strerror(err_code);
        return false;
    }

    try {
        ifs >> out_json;
    } catch (const std::exception& e) {
        err_code = EINVAL;
        err_msg  = std::string(plugin_name) + ": JSON parse error in '" + location + "': " + e.what();
        return false;
    }

    if (out_json.contains("device")) {
        err_code = EINVAL;
        err_msg =
            std::string(plugin_name) + ": 'device' must be configured via CLI property, not inside '" + location + "'";
        return false;
    }

    err_code = 0;
    return true;
}

enum class DataFormat { U8, I8, U16, I16, U32, I32, F32, Bytes };

struct FieldSchema {
    std::string name;
    size_t      len{1};
    DataFormat  format{DataFormat::Bytes};
    bool        big_endian{true};
};

inline bool parse_endian_str(const std::string& s, bool& out_big_endian) {
    if (s == "big") {
        out_big_endian = true;
        return true;
    }
    if (s == "little") {
        out_big_endian = false;
        return true;
    }
    return false;
}

inline bool parse_data_format(const std::string& fmt_str, DataFormat& out_fmt, size_t& expected_len) {
    if (fmt_str == "u8") {
        out_fmt      = DataFormat::U8;
        expected_len = 1;
        return true;
    }
    if (fmt_str == "i8") {
        out_fmt      = DataFormat::I8;
        expected_len = 1;
        return true;
    }
    if (fmt_str == "u16") {
        out_fmt      = DataFormat::U16;
        expected_len = 2;
        return true;
    }
    if (fmt_str == "i16") {
        out_fmt      = DataFormat::I16;
        expected_len = 2;
        return true;
    }
    if (fmt_str == "u32") {
        out_fmt      = DataFormat::U32;
        expected_len = 4;
        return true;
    }
    if (fmt_str == "i32") {
        out_fmt      = DataFormat::I32;
        expected_len = 4;
        return true;
    }
    if (fmt_str == "f32") {
        out_fmt      = DataFormat::F32;
        expected_len = 4;
        return true;
    }
    if (fmt_str == "bytes" || fmt_str.empty()) {
        out_fmt      = DataFormat::Bytes;
        expected_len = 0;
        return true;
    }
    return false;
}

// Shared schema parser for root 'endian' and 'fields' array across I2C and SPI sources
inline bool parse_field_schema(const nlohmann::json& root, const char* plugin_name,
                               std::vector<FieldSchema>& out_fields, size_t& out_total_len, std::string& err_msg) {
    out_fields.clear();
    out_total_len = 0;

    bool root_big_endian = true;
    if (root.contains("endian")) {
        if (!root["endian"].is_string() || !parse_endian_str(root["endian"].get<std::string>(), root_big_endian)) {
            err_msg = std::string(plugin_name) + ": 'endian' must be 'big' or 'little'";
            return false;
        }
    }

    if (!root.contains("fields") || !root["fields"].is_array() || root["fields"].empty()) {
        err_msg = std::string(plugin_name) + ": missing or empty 'fields' array";
        return false;
    }

    for (const auto& item : root["fields"]) {
        if (!item.is_object()) {
            err_msg = std::string(plugin_name) + ": each entry in 'fields' must be an object";
            return false;
        }

        FieldSchema spec{};
        spec.name       = item.value("name", "");
        spec.big_endian = root_big_endian;

        if (item.contains("endian")) {
            if (!item["endian"].is_string() || !parse_endian_str(item["endian"].get<std::string>(), spec.big_endian)) {
                err_msg = std::string(plugin_name) + ": invalid 'endian' on field '" + spec.name + "'";
                return false;
            }
        }

        size_t            expected_len = 0;
        const std::string fmt_str      = item.value("format", "bytes");
        if (!parse_data_format(fmt_str, spec.format, expected_len)) {
            err_msg = std::string(plugin_name) + ": unsupported format '" + fmt_str + "'";
            return false;
        }

        if (item.contains("len")) {
            if (!item["len"].is_number_unsigned() || item["len"].get<size_t>() == 0) {
                err_msg = std::string(plugin_name) + ": invalid 'len' on field '" + spec.name + "'";
                return false;
            }
            spec.len = item["len"].get<size_t>();
        } else {
            spec.len = (expected_len > 0) ? expected_len : 0;  // 0 signals caller to infer if applicable
        }

        if (expected_len > 0 && spec.len != expected_len) {
            err_msg =
                std::string(plugin_name) + ": 'len' mismatch for format '" + fmt_str + "' on field '" + spec.name + "'";
            return false;
        }

        out_total_len += spec.len;
        out_fields.push_back(std::move(spec));
    }

    return true;
}

inline double decode_numeric_field(const uint8_t* ptr, size_t len, const FieldSchema& spec) {
    if (!ptr || len == 0 || spec.format == DataFormat::Bytes) {
        return 0.0;
    }

    if (spec.format == DataFormat::U8 && len >= 1) {
        return static_cast<double>(ptr[0]);
    }
    if (spec.format == DataFormat::I8 && len >= 1) {
        return static_cast<double>(static_cast<int8_t>(ptr[0]));
    }

    if ((spec.format == DataFormat::U16 || spec.format == DataFormat::I16) && len >= 2) {
        uint16_t raw = spec.big_endian ? (static_cast<uint16_t>(ptr[0]) << 8) | static_cast<uint16_t>(ptr[1])
                                       : (static_cast<uint16_t>(ptr[1]) << 8) | static_cast<uint16_t>(ptr[0]);
        if (spec.format == DataFormat::I16) {
            return static_cast<double>(static_cast<int16_t>(raw));
        }
        return static_cast<double>(raw);
    }

    if ((spec.format == DataFormat::U32 || spec.format == DataFormat::I32 || spec.format == DataFormat::F32) &&
        len >= 4) {
        uint32_t raw = spec.big_endian ? (static_cast<uint32_t>(ptr[0]) << 24) | (static_cast<uint32_t>(ptr[1]) << 16) |
                                             (static_cast<uint32_t>(ptr[2]) << 8) | static_cast<uint32_t>(ptr[3])
                                       : (static_cast<uint32_t>(ptr[3]) << 24) | (static_cast<uint32_t>(ptr[2]) << 16) |
                                             (static_cast<uint32_t>(ptr[1]) << 8) | static_cast<uint32_t>(ptr[0]);
        if (spec.format == DataFormat::I32) {
            return static_cast<double>(static_cast<int32_t>(raw));
        }
        if (spec.format == DataFormat::F32) {
            float f = 0.0f;
            std::memcpy(&f, &raw, sizeof(float));
            return static_cast<double>(f);
        }
        return static_cast<double>(raw);
    }

    return 0.0;
}

class PolledWorker {
 public:
    PolledWorker() : _timer(_io), _running(false) {}

    ~PolledWorker() { stop(); }

    PolledWorker(const PolledWorker&) = delete;
    PolledWorker& operator=(const PolledWorker&) = delete;

    void start(uint64_t interval_ms, std::function<bool()> tick_fn) {
        if (_running.load(std::memory_order_acquire)) {
            return;
        }
        _interval_ms = std::max<uint64_t>(1, interval_ms);
        _tick_fn     = std::move(tick_fn);
        _running.store(true, std::memory_order_release);

        _io.restart();
        schedule();

        _worker = std::thread([this]() {
            _io.run();
            _running.store(false, std::memory_order_release);
        });
    }

    void stop() {
        _running.store(false, std::memory_order_release);
        asio::error_code ec;
        _timer.cancel(ec);
        _io.stop();
        if (_worker.joinable()) {
            _worker.join();
        }
    }

    bool is_running() const { return _running.load(std::memory_order_acquire); }

 private:
    void schedule() {
        if (!_running.load(std::memory_order_acquire)) {
            return;
        }
        _timer.expires_after(std::chrono::milliseconds(_interval_ms));
        _timer.async_wait([this](const asio::error_code& ec) {
            if (ec || !_running.load(std::memory_order_acquire)) {
                return;
            }
            if (_tick_fn && _tick_fn()) {
                schedule();
            }
        });
    }

    asio::io_context      _io{1};
    asio::steady_timer    _timer;
    std::atomic<bool>     _running;
    std::thread           _worker;
    uint64_t              _interval_ms{100};
    std::function<bool()> _tick_fn;
};

}  // namespace solis::hw

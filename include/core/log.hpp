
#pragma once
#include "bus.hpp"

#include <cstdlib>
#include <string>
#include <unistd.h>
#include <iostream>

#include <dlfcn.h>
#include <filesystem>

namespace solis {

namespace {
    constexpr std::string_view extract_module_name(std::string_view path) noexcept {
        const size_t slash = path.find_last_of("/\\");
        if (slash != std::string_view::npos) {
            path.remove_prefix(slash + 1);
        }
        const size_t dot = path.find_last_of('.');
        if (dot != std::string_view::npos) {
            path = path.substr(0, dot);
        }
        return path;
    }
}  // namespace

#ifdef SOLIS_DEBUG_BUILD
#define SOLIS_CORE_LOG_ERROR(src, text) \
    solis::LogConfig::core_log(solis::extract_module_name(__FILE__), solis::MessageType::ERROR, src, text)
#define SOLIS_CORE_LOG_WARN(src, text) \
    solis::LogConfig::core_log(solis::extract_module_name(__FILE__), solis::MessageType::WARNING, src, text)
#define SOLIS_CORE_LOG_INFO(src, text) \
    solis::LogConfig::core_log(solis::extract_module_name(__FILE__), solis::MessageType::INFO, src, text)
#define SOLIS_CORE_LOG_DEBUG(src, text) \
    solis::LogConfig::core_log(solis::extract_module_name(__FILE__), solis::MessageType::DEBUG, src, text)
#define SOLIS_CORE_LOG_FLUSH() solis::LogConfig::core_log_flush()
#define SOLIS_CORE_LOG_SCOPE() solis::CoreLogScope _solis_log_scope_##__LINE__
#else
#define SOLIS_CORE_LOG_ERROR(src, text) ((void)0)
#define SOLIS_CORE_LOG_WARN(src, text)  ((void)0)
#define SOLIS_CORE_LOG_INFO(src, text)  ((void)0)
#define SOLIS_CORE_LOG_DEBUG(src, text) ((void)0)
#define SOLIS_CORE_LOG_FLUSH()          ((void)0)
#define SOLIS_CORE_LOG_SCOPE()          ((void)0)
#endif

enum class LogLevel : int { ERROR = 0, WARN = 1, INFO = 2, DEBUG = 3 };

struct AnsiColors {
    const char* reset   = "\033[0m";
    const char* bold    = "\033[1m";
    const char* dim     = "\033[2m";
    const char* red     = "\033[31m";
    const char* green   = "\033[32m";
    const char* yellow  = "\033[33m";
    const char* blue    = "\033[34m";
    const char* magenta = "\033[35m";
    const char* cyan    = "\033[36m";
};

class LogConfig {
 public:
    static const LogConfig& instance() {
        static const LogConfig inst;
        return inst;
    }

    const AnsiColors& colors() const noexcept { return _colors; }
    LogLevel          level() const noexcept { return _level; }

    // Allow manual override if CLI flag --log-level is passed
    static LogLevel parse_level(const char* raw_val) {
        if (!raw_val || *raw_val == '\0') {
            return LogLevel::ERROR;
        }
        std::string val = to_lower(raw_val);
        if (val == "3" || val == "debug" || val == "all") return LogLevel::DEBUG;
        if (val == "2" || val == "info") return LogLevel::INFO;
        if (val == "1" || val == "warn" || val == "warning") return LogLevel::WARN;
        return LogLevel::ERROR;
    }

    static void print_bus_message(const solis::Message& msg) {
        using solis::LogConfig;
        using solis::LogLevel;
        using solis::MessageType;

        const auto& cfg = LogConfig::instance();
        const auto& c   = cfg.colors();

        if (msg.type == MessageType::ERROR) {
            std::cerr << c.bold << c.red << "[ERROR]" << c.reset << " " << c.dim << "[" << msg.source_name << "]"
                      << c.reset << " " << msg.text << "\n";
            if (!msg.debug_info.empty()) {
                std::cerr << "        " << c.dim << "Debug: " << msg.debug_info << c.reset << "\n";
            }
        } else if (msg.type == MessageType::EOS) {
            std::cout << c.bold << c.magenta << "[EOS]  " << c.reset << " " << c.dim << "[" << msg.source_name << "]"
                      << c.reset << " " << c.green << "Stream finished" << c.reset << "\n";
        } else if (msg.type == MessageType::WARNING && cfg.level() >= LogLevel::WARN) {
            std::cerr << c.bold << c.yellow << "[WARN] " << c.reset << " " << c.dim << "[" << msg.source_name << "]"
                      << c.reset << " " << msg.text << "\n";
        } else if (msg.type == MessageType::INFO && cfg.level() >= LogLevel::INFO) {
            std::cout << c.bold << c.green << "[INFO] " << c.reset << " " << c.dim << "[" << msg.source_name << "]"
                      << c.reset << " " << msg.text << "\n";
        } else if (msg.type == MessageType::DEBUG && cfg.level() >= LogLevel::DEBUG) {
            std::cout << c.bold << c.green << "[DEBUG] " << c.reset << " " << c.dim << "[" << msg.source_name << "]"
                      << c.reset << " " << msg.text << "\n";
        }
    }

    // Single core_log entry point: accumulates messages into buffer keyed by module_id (__FILE__)
    static void core_log(std::string_view module_id, solis::MessageType type, std::string src, std::string text);
    static void core_log_flush();

 private:
    LogConfig() {
        const bool force_color = (std::getenv("FORCE_COLOR") != nullptr);
        const bool no_color    = (std::getenv("NO_COLOR") != nullptr);
        if (no_color || (!force_color && !isatty(STDOUT_FILENO))) {
            _colors = AnsiColors{"", "", "", "", "", "", "", "", ""};
        }
        _level = parse_level(std::getenv("SOLIS_LOG_LEVEL"));
    }

    static std::string to_lower(std::string s) {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    AnsiColors _colors{};
    LogLevel   _level{LogLevel::ERROR};
};

struct CoreLogScope {
    ~CoreLogScope() noexcept { LogConfig::core_log_flush(); }
};

}  // namespace solis

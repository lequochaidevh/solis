
#pragma once
#include "bus.hpp"

#include <cstdlib>
#include <string>
#include <unistd.h>
#include <iostream>

namespace solis {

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
            std::cout << c.bold << c.cyan << "[INFO] " << c.reset << " " << c.dim << "[" << msg.source_name << "]"
                      << c.reset << " " << msg.text << "\n";
        }
    }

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

}  // namespace solis

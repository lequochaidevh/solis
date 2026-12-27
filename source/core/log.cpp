#include "log.hpp"
#include <unordered_set>
namespace solis {

namespace {

    struct LogEntry {
        MessageType type;
        std::string src;
        std::string text;
    };

    // Buffer tích lũy theo ID là tên file/module ("pad", "packet", ...) trên từng luồng
    thread_local std::unordered_map<std::string, std::vector<LogEntry>> t_log_buffers;

    const std::unordered_set<std::string>& enabled_modules() {
        static const std::unordered_set<std::string> mods = [] {
            std::unordered_set<std::string> result;
            const char*                     env = std::getenv("CORE_LOG_MODULE");
            if (env && *env != '\0') {
                std::stringstream ss(env);
                std::string       item;
                while (std::getline(ss, item, ',')) {
                    if (!item.empty()) {
                        result.insert(item);
                    }
                }
            }
            return result;
        }();
        return mods;
    }

    bool is_module_allowed(std::string_view module_id) {
        const auto& mods = enabled_modules();
        if (mods.empty() || mods.count("all") || mods.count("*")) {
            return true;
        }
        return mods.count(std::string(module_id)) > 0;
    }

}  // namespace

void LogConfig::core_log(std::string_view module_id, solis::MessageType type, std::string src, std::string text) {
    if (!is_module_allowed(module_id)) {
        return;
    }

    t_log_buffers[std::string(module_id)].push_back(LogEntry{type, std::move(src), std::move(text)});
}

void LogConfig::core_log_flush() {
    if (t_log_buffers.empty()) {
        return;
    }

    for (const auto& [mod, entries] : t_log_buffers) {
        if (entries.empty()) {
            continue;
        }

        Message msg;
        msg.type        = entries[0].type;
        msg.source_name = mod;
        msg.text        = "[" + entries[0].src + "] " + entries[0].text;

        for (size_t i = 1; i < entries.size(); ++i) {
            if (!msg.debug_info.empty()) {
                msg.debug_info += "\n";
            }
            msg.debug_info += "[" + entries[i].src + "] " + entries[i].text;
        }

        print_bus_message(msg);
    }

    t_log_buffers.clear();
}

}  // namespace solis
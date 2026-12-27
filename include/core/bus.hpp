#pragma once

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace solis {

enum class MessageType : uint32_t {
    UNKNOWN       = 0,
    EOS           = 1 << 0,  // End-of-Stream reached
    ERROR         = 1 << 1,  // Fatal element error
    WARNING       = 1 << 2,  // Non-fatal warning
    INFO          = 1 << 3,  // Informational status
    STATE_CHANGED = 1 << 4,  // Element or Pipeline state transition
    APPLICATION   = 1 << 5,  // Custom user/plugin message
    DEBUG         = 1 << 6,  // Informational status
    ANY           = 0xFFFFFFFF
};

inline constexpr MessageType operator|(MessageType a, MessageType b) noexcept {
    return static_cast<MessageType>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}

inline constexpr bool has_flag(MessageType mask, MessageType flag) noexcept {
    return (static_cast<uint32_t>(mask) & static_cast<uint32_t>(flag)) != 0;
}

struct Message {
    MessageType type{MessageType::UNKNOWN};
    std::string source_name;  // Name of the Element that posted the message
    std::string text;         // Human-readable description
    std::string debug_info;   // Optional technical details (file, line, errno)
    int         code{0};      // Optional error/status code
    uint64_t    timestamp_ns{0};

    static std::shared_ptr<Message> make(MessageType type, const std::string& source_name, const std::string& text = "",
                                         const std::string& debug_info = "", int code = 0);
};

using MessagePtr  = std::shared_ptr<Message>;
using BusCallback = std::function<bool(const MessagePtr&)>;  // Return false to remove watch

class Bus {
 public:
    Bus()  = default;
    ~Bus() = default;

    Bus(const Bus&) = delete;
    Bus& operator=(const Bus&) = delete;

    // Thread-safe post from any Element worker thread
    bool post(MessagePtr msg);

    // Non-blocking poll (returns nullptr if queue is empty)
    MessagePtr pop(MessageType filter = MessageType::ANY);

    // Blocking wait with timeout (ideal for main loop in solis-launch)
    MessagePtr timed_pop(std::chrono::milliseconds timeout, MessageType filter = MessageType::ANY);

    // Synchronous watch callback invoked immediately upon post()
    uint64_t add_watch(BusCallback cb, MessageType filter = MessageType::ANY);
    void     remove_watch(uint64_t watch_id);

    // Enable/disable accepting new messages (flushed on pipeline reset)
    void set_flushing(bool flushing);
    void clear();

 private:
    struct WatchEntry {
        uint64_t    id;
        MessageType filter;
        BusCallback callback;
    };

    mutable std::mutex      _mutex;
    std::condition_variable _cv;
    std::deque<MessagePtr>  _queue;
    std::vector<WatchEntry> _watches;
    uint64_t                _next_watch_id{1};
    bool                    _flushing{false};
};

using BusPtr = std::shared_ptr<Bus>;

}  // namespace solis

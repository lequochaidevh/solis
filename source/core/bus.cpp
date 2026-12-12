#include "bus.hpp"

#include <algorithm>
#include <vector>

namespace solis {

std::shared_ptr<Message> Message::make(MessageType type, const std::string& source_name, const std::string& text,
                                       const std::string& debug_info, int code) {
    auto msg          = std::make_shared<Message>();
    msg->type         = type;
    msg->source_name  = source_name;
    msg->text         = text;
    msg->debug_info   = debug_info;
    msg->code         = code;
    msg->timestamp_ns = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
    return msg;
}

bool Bus::post(MessagePtr msg) {
    if (!msg) {
        return false;
    }

    std::vector<WatchEntry> matched_watches;

    {
        std::lock_guard<std::mutex> lock(_mutex);
        if (_flushing) {
            return false;
        }

        // Snapshot matching watches so callbacks execute outside the lock (prevents deadlocks)
        for (const auto& entry : _watches) {
            if (has_flag(entry.filter, msg->type)) {
                matched_watches.push_back(entry);
            }
        }

        _queue.push_back(msg);
    }

    _cv.notify_all();

    if (!matched_watches.empty()) {
        std::vector<uint64_t> expired_ids;
        for (const auto& entry : matched_watches) {
            if (entry.callback && !entry.callback(msg)) {
                expired_ids.push_back(entry.id);
            }
        }

        if (!expired_ids.empty()) {
            std::lock_guard<std::mutex> lock(_mutex);
            _watches.erase(std::remove_if(_watches.begin(), _watches.end(),
                                          [&](const WatchEntry& e) {
                                              return std::find(expired_ids.begin(), expired_ids.end(), e.id) !=
                                                     expired_ids.end();
                                          }),
                           _watches.end());
        }
    }

    return true;
}

MessagePtr Bus::pop(MessageType filter) {
    std::lock_guard<std::mutex> lock(_mutex);
    for (auto it = _queue.begin(); it != _queue.end(); ++it) {
        if (has_flag(filter, (*it)->type)) {
            MessagePtr matched = std::move(*it);
            _queue.erase(it);
            return matched;
        }
    }
    return nullptr;
}

MessagePtr Bus::timed_pop(std::chrono::milliseconds timeout, MessageType filter) {
    std::unique_lock<std::mutex> lock(_mutex);

    auto find_matching = [&]() -> std::deque<MessagePtr>::iterator {
        return std::find_if(_queue.begin(), _queue.end(),
                            [&](const MessagePtr& m) { return has_flag(filter, m->type); });
    };

    auto it = find_matching();
    if (it != _queue.end()) {
        MessagePtr matched = std::move(*it);
        _queue.erase(it);
        return matched;
    }

    if (timeout.count() <= 0 || _flushing) {
        return nullptr;
    }

    _cv.wait_for(lock, timeout, [&]() { return _flushing || find_matching() != _queue.end(); });

    if (_flushing) {
        return nullptr;
    }

    it = find_matching();
    if (it != _queue.end()) {
        MessagePtr matched = std::move(*it);
        _queue.erase(it);
        return matched;
    }

    return nullptr;
}

uint64_t Bus::add_watch(BusCallback cb, MessageType filter) {
    if (!cb) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(_mutex);
    const uint64_t              id = _next_watch_id++;
    _watches.push_back(WatchEntry{id, filter, std::move(cb)});
    return id;
}

void Bus::remove_watch(uint64_t watch_id) {
    std::lock_guard<std::mutex> lock(_mutex);
    _watches.erase(
        std::remove_if(_watches.begin(), _watches.end(), [&](const WatchEntry& e) { return e.id == watch_id; }),
        _watches.end());
}

void Bus::set_flushing(bool flushing) {
    {
        std::lock_guard<std::mutex> lock(_mutex);
        _flushing = flushing;
    }
    if (flushing) {
        // Wake up any threads blocked inside timed_pop()
        _cv.notify_all();
    }
}

void Bus::clear() {
    std::lock_guard<std::mutex> lock(_mutex);
    _queue.clear();
}

}  // namespace solis

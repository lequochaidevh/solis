#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <type_traits>
#include <typeindex>
#include <unordered_map>
#include <utility>
#include <algorithm>

namespace solis {

constexpr uint64_t hash_type(const char* str, uint64_t hash = 14695981039346656037ULL) noexcept {
    return (*str == '\0') ? hash : hash_type(str + 1, (hash ^ static_cast<uint8_t>(*str)) * 1099511628211ULL);
}

struct TypeDescriptor {
    std::string name;
    uint64_t    id;
    TypeDescriptor(std::string type_name = "any") : name(std::move(type_name)), id(hash_type(this->name.c_str())) {}
    bool is_compatible_with(const TypeDescriptor& other) const;
};

struct MetaEntry {
    std::string           key;
    std::shared_ptr<void> value;
    std::type_index       type{typeid(void)};
};

struct Packet {
    std::shared_ptr<void> data;
    TypeDescriptor        type;
    uint64_t              timestamp_ns{0};
    size_t                size_bytes{0};

    Packet() = default;

    // Custom copy constructor required because std::mutex is non-copyable.
    Packet(const Packet& other)
        : data(other.data), type(other.type), timestamp_ns(other.timestamp_ns), size_bytes(other.size_bytes) {
        std::lock_guard<std::mutex> lock(other._meta_mutex);
        _meta_chain = other._meta_chain;
    }
    Packet& operator=(const Packet&) = delete;
    Packet(Packet&&)                 = delete;
    Packet& operator=(Packet&&) = delete;

    // Zero-copy packet factory
    template <typename T>
    static std::shared_ptr<Packet> make(std::shared_ptr<T> payload, const std::string& type_name) {
        auto pkt  = std::make_shared<Packet>();
        pkt->type = TypeDescriptor(type_name);
        pkt->timestamp_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();

        if constexpr (std::is_same_v<T, std::string>) {
            pkt->size_bytes = payload ? payload->size() : 0;
        } else {
            pkt->size_bytes = payload ? sizeof(T) : 0;
        }

        pkt->data = std::static_pointer_cast<void>(std::move(payload));
        return pkt;
    }

    template <typename T>
    std::shared_ptr<T> get() const {
        return std::static_pointer_cast<T>(data);
    }

    // Shallow zero-copy clone of the Packet wrapper
    std::shared_ptr<Packet> shallow_clone() const { return std::make_shared<Packet>(*this); }

    static std::shared_ptr<Packet> make_writable(std::shared_ptr<Packet>& pkt) {
        if (pkt && pkt.use_count() > 1) {
            pkt = pkt->shallow_clone();
        }
        return pkt;
    }

    // Thread-safe metadata operations
    template <typename T>
    void set_meta(const std::string& key, std::shared_ptr<T> value) {
        std::lock_guard<std::mutex> lock(_meta_mutex);
        for (auto it = _meta_chain.rbegin(); it != _meta_chain.rend(); ++it) {
            if (it->key == key) {
                it->value = std::move(value);
                it->type  = std::type_index(typeid(T));
                return;
            }
        }
        _meta_chain.push_back(MetaEntry{key, std::move(value), std::type_index(typeid(T))});
    }

    // Appends to chain without overwriting (meta1 -> meta2 -> meta3)
    template <typename T>
    void append_meta(const std::string& key, std::shared_ptr<T> value) {
        std::lock_guard<std::mutex> lock(_meta_mutex);
        _meta_chain.push_back(MetaEntry{key, std::move(value), std::type_index(typeid(T))});
    }

    // Gets the most recent entry matching key & type
    template <typename T>
    std::shared_ptr<T> get_meta(const std::string& key) const {
        std::lock_guard<std::mutex> lock(_meta_mutex);
        for (auto it = _meta_chain.rbegin(); it != _meta_chain.rend(); ++it) {
            if (it->key == key) {
                return (it->type == std::type_index(typeid(T))) ? std::static_pointer_cast<T>(it->value) : nullptr;
            }
        }
        return nullptr;
    }

    // Gets the full ordered chain (meta1 -> meta2 -> meta3) for a key
    template <typename T>
    std::vector<std::shared_ptr<T>> get_all_meta(const std::string& key) const {
        std::lock_guard<std::mutex>     lock(_meta_mutex);
        std::vector<std::shared_ptr<T>> result;
        for (const auto& entry : _meta_chain) {
            if (entry.key == key && entry.type == std::type_index(typeid(T))) {
                result.push_back(std::static_pointer_cast<T>(entry.value));
            }
        }
        return result;
    }

    template <typename T>
    bool has_meta(const std::string& key) const {
        std::lock_guard<std::mutex> lock(_meta_mutex);
        for (auto it = _meta_chain.rbegin(); it != _meta_chain.rend(); ++it) {
            if (it->key == key) {
                return it->type == std::type_index(typeid(T));
            }
        }
        return false;
    }

    // Removes all metadata entries matching key
    bool remove_meta(const std::string& key) {
        std::lock_guard<std::mutex> lock(_meta_mutex);
        const auto                  old_size = _meta_chain.size();
        _meta_chain.erase(
            std::remove_if(_meta_chain.begin(), _meta_chain.end(), [&](const MetaEntry& e) { return e.key == key; }),
            _meta_chain.end());
        return _meta_chain.size() != old_size;
    }

 private:
    mutable std::mutex     _meta_mutex;
    std::vector<MetaEntry> _meta_chain;
};

using PacketPtr = std::shared_ptr<Packet>;

}  // namespace solis

#pragma once
#include "dynamic_bytes.hpp"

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

class Packet {
 public:
    Packet() = default;

    // Custom copy constructor required because std::mutex is non-copyable.
    Packet(const Packet& other)
        : _data(other._data), _type(other._type), _timestamp_ns(other._timestamp_ns), _size_bytes(other._size_bytes) {
        std::lock_guard<std::mutex> lock(other._meta_mutex);
        _meta_chain = other._meta_chain;
    }

    Packet& operator=(const Packet&) = delete;
    Packet(Packet&&)                 = delete;
    Packet& operator=(Packet&&) = delete;

    // --- Factory & Copy-on-Write ---
    template <typename T>
    static std::shared_ptr<Packet> make(std::shared_ptr<T> payload, const std::string& type_name) {
        auto pkt   = std::make_shared<Packet>();
        pkt->_type = TypeDescriptor(type_name);
        pkt->_timestamp_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();

        if constexpr (std::is_same_v<T, std::string>) {
            pkt->_size_bytes = payload ? payload->size() : 0;
        } else {
            pkt->_size_bytes = payload ? sizeof(T) : 0;
        }

        pkt->_data = std::static_pointer_cast<void>(std::move(payload));
        return pkt;
    }

    std::shared_ptr<Packet> shallow_clone() const { return std::make_shared<Packet>(*this); }

    static std::shared_ptr<Packet> make_writable(std::shared_ptr<Packet>& pkt) {
        if (pkt && pkt.use_count() > 1) {
            pkt = pkt->shallow_clone();
        }
        return pkt;
    }

    // Safe mutable payload access (automatically clones Packet wrapper if shared)
    template <typename T>
    static std::shared_ptr<T> get_writable(std::shared_ptr<Packet>& pkt) {
        if (!pkt || !pkt->_data) return nullptr;

        // Clone Packet wrapper if multiple PacketPtrs share the wrapper
        if (pkt.use_count() > 1) {
            pkt = pkt->shallow_clone();  // Increase ref-count of pkt->data
        }

        // Clone underlying payload T if multiple Packet wrappers share the same _data!
        if (pkt->_data.use_count() > 1) {
            auto src_ptr = std::static_pointer_cast<const T>(pkt->_data);
            auto copy    = std::make_shared<T>(*src_ptr);
            pkt->_data   = std::static_pointer_cast<void>(copy);
            return copy;
        }

        return std::static_pointer_cast<T>(pkt->_data);
    }

    // --- Read-Only Core Accessors ---
    const TypeDescriptor& type() const noexcept { return _type; }
    uint64_t              timestamp_ns() const noexcept { return _timestamp_ns; }
    size_t                size_bytes() const noexcept { return _size_bytes; }
    bool                  has_data() const noexcept { return _data != nullptr; }

    template <typename T>
    std::shared_ptr<const T> get() const {
        return std::static_pointer_cast<const T>(_data);
    }

    void set_timestamp_ns(uint64_t ts_ns) noexcept { _timestamp_ns = ts_ns; }

    // --- Unified Thread-Safe Metadata API ---
    // Key defaults to typeid(T).name() when omitted. Accepts values/structs directly.
    template <typename T>
    void set_meta(std::shared_ptr<T> value, const std::string& key = "") {
        const std::string&          resolved_key = key.empty() ? typeid(T).name() : key;
        std::lock_guard<std::mutex> lock(_meta_mutex);
        for (auto it = _meta_chain.rbegin(); it != _meta_chain.rend(); ++it) {
            if (it->key == resolved_key) {
                it->value = std::move(value);
                it->type  = std::type_index(typeid(T));
                return;
            }
        }
        _meta_chain.push_back(MetaEntry{resolved_key, std::move(value), std::type_index(typeid(T))});
    }

    template <typename T>
    void append_meta(std::shared_ptr<T> value, const std::string& key = "") {
        const std::string&          resolved_key = key.empty() ? typeid(T).name() : key;
        std::lock_guard<std::mutex> lock(_meta_mutex);
        _meta_chain.push_back(MetaEntry{resolved_key, std::move(value), std::type_index(typeid(T))});
    }

    template <typename T>
    std::shared_ptr<const T> get_meta(const std::string& key = "") const {
        const std::string&          resolved_key = key.empty() ? typeid(T).name() : key;
        std::lock_guard<std::mutex> lock(_meta_mutex);
        for (auto it = _meta_chain.rbegin(); it != _meta_chain.rend(); ++it) {
            if (it->key == resolved_key) {
                return (it->type == std::type_index(typeid(T))) ? std::static_pointer_cast<const T>(it->value)
                                                                : nullptr;
            }
        }
        return nullptr;
    }

    template <typename T>
    std::vector<std::shared_ptr<const T>> get_all_meta(const std::string& key = "") const {
        const std::string&                    resolved_key = key.empty() ? typeid(T).name() : key;
        std::lock_guard<std::mutex>           lock(_meta_mutex);
        std::vector<std::shared_ptr<const T>> result;
        for (const auto& entry : _meta_chain) {
            if (entry.key == resolved_key && entry.type == std::type_index(typeid(T))) {
                result.push_back(std::static_pointer_cast<const T>(entry.value));
            }
        }
        return result;
    }

    bool remove_meta(const std::string& key) {
        std::lock_guard<std::mutex> lock(_meta_mutex);
        const auto                  old_size = _meta_chain.size();
        _meta_chain.erase(
            std::remove_if(_meta_chain.begin(), _meta_chain.end(), [&](const MetaEntry& e) { return e.key == key; }),
            _meta_chain.end());
        return _meta_chain.size() != old_size;
    }

    template <typename T>
    bool remove_meta() {
        return remove_meta(typeid(T).name());
    }

 private:
    struct MetaEntry {
        std::string           key;
        std::shared_ptr<void> value;
        std::type_index       type{typeid(void)};
    };

    template <typename T>
    void set_meta_impl(std::shared_ptr<T> value, const std::string& key) {
        const std::string&          resolved_key = key.empty() ? typeid(T).name() : key;
        std::lock_guard<std::mutex> lock(_meta_mutex);
        for (auto it = _meta_chain.rbegin(); it != _meta_chain.rend(); ++it) {
            if (it->key == resolved_key) {
                it->value = std::move(value);
                it->type  = std::type_index(typeid(T));
                return;
            }
        }
        _meta_chain.push_back(MetaEntry{resolved_key, std::move(value), std::type_index(typeid(T))});
    }

    template <typename T>
    void append_meta_impl(std::shared_ptr<T> value, const std::string& key) {
        const std::string&          resolved_key = key.empty() ? typeid(T).name() : key;
        std::lock_guard<std::mutex> lock(_meta_mutex);
        _meta_chain.push_back(MetaEntry{resolved_key, std::move(value), std::type_index(typeid(T))});
    }

    std::shared_ptr<void>  _data;
    TypeDescriptor         _type;
    uint64_t               _timestamp_ns{0};
    size_t                 _size_bytes{0};
    mutable std::mutex     _meta_mutex;
    std::vector<MetaEntry> _meta_chain;
};

using PacketPtr = std::shared_ptr<Packet>;

}  // namespace solis

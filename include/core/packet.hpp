#pragma once
#include "dynamic_bytes.hpp"
#include "log.hpp"
#include "result.hpp"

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

#ifdef __linux__
#include <sys/uio.h>
#endif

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

// Immutable zero-copy memory view backed by a shared_ptr owner
struct BufferSlice {
    std::shared_ptr<const void> owner;
    const uint8_t*              ptr{nullptr};
    size_t                      size{0};

    bool empty() const noexcept { return size == 0 || ptr == nullptr; }

    // Create a zero-copy slice owning a std::string
    static BufferSlice from_string(std::string str) {
        if (str.empty()) {
            return {};
        }
        auto         holder   = std::make_shared<std::string>(std::move(str));
        const auto*  data_ptr = reinterpret_cast<const uint8_t*>(holder->data());
        const size_t len      = holder->size();
        return BufferSlice{std::move(holder), data_ptr, len};
    }

    // Create a zero-copy slice owning a byte vector
    static BufferSlice from_bytes(std::vector<uint8_t> bytes) {
        if (bytes.empty()) {
            return {};
        }
        auto           holder   = std::make_shared<std::vector<uint8_t>>(std::move(bytes));
        const uint8_t* data_ptr = holder->data();
        const size_t   len      = holder->size();
        return BufferSlice{std::move(holder), data_ptr, len};
    }

    // Create a non-copying sub-view into an existing slice
    BufferSlice subview(size_t offset, size_t len) const {
        if (offset > size || len > size - offset) {
            throw std::out_of_range("BufferSlice::subview out of range");
        }
        if (len == 0) {
            return {};
        }
        return BufferSlice{owner, ptr + offset, len};
    }
};

class Packet {
 public:
    Packet() = default;

    // Custom copy constructor required because std::mutex is non-copyable.
    Packet(const Packet& other)
        : _data(other._data),
          _type(other._type),
          _timestamp_ns(other._timestamp_ns),
          _size_bytes(other._size_bytes),
          _slices(other._slices) {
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

    // Construct a Packet directly from a single BufferSlice (0-copy)
    static std::shared_ptr<Packet> make_sliced(BufferSlice slice, TypeDescriptor type) {
        auto pkt   = std::make_shared<Packet>();
        pkt->_type = std::move(type);
        if (!slice.empty()) {
            pkt->_slices.push_back(std::move(slice));
        }
        return pkt;
    }

    // Prepend a slice to the front of the chain (0-copy of existing slices)
    void prepend_slice(BufferSlice slice) {
        if (slice.empty()) {
            return;
        }
        _slices.insert(_slices.begin(), std::move(slice));
    }

    // Append a slice to the back of the chain (0-copy of existing slices)
    void append_slice(BufferSlice slice) {
        if (slice.empty()) {
            return;
        }
        _slices.push_back(std::move(slice));
    }

    const std::vector<BufferSlice>& slices() const noexcept { return _slices; }

    bool has_slices() const noexcept { return !_slices.empty(); }

    size_t total_slice_bytes() const noexcept {
        size_t total = 0;
        for (const auto& s : _slices) {
            total += s.size;
        }
        return total;
    }

    // Zero-copy sub-packet slicing across arbitrary slice boundaries
    std::shared_ptr<Packet> sub_slice(size_t offset, size_t len) const {
        if (offset > total_slice_bytes() || len > total_slice_bytes() - offset) {
            throw std::out_of_range("Packet::sub_slice out of range");
        }

        auto out = shallow_clone();
        out->_slices.clear();
        if (len == 0) {
            return out;
        }

        size_t cursor    = 0;
        size_t remaining = len;
        for (const auto& s : _slices) {
            const size_t s_end = cursor + s.size;
            if (s_end <= offset) {
                cursor = s_end;
                continue;
            }
            const size_t local_start = (offset > cursor) ? (offset - cursor) : 0;
            const size_t take        = std::min(s.size - local_start, remaining);
            out->_slices.push_back(s.subview(local_start, take));
            remaining -= take;
            cursor = s_end;
            if (remaining == 0) {
                break;
            }
        }
        return out;
    }

#ifdef __linux__
    // Export POSIX iovec array for zero-copy writev() / sendmsg() socket & file I/O
    std::vector<struct iovec> to_iovec() const {
        std::vector<struct iovec> vec;
        vec.reserve(_slices.size());
        for (const auto& s : _slices) {
            if (!s.empty()) {
                vec.push_back(iovec{const_cast<uint8_t*>(s.ptr), s.size});
            }
        }
        return vec;
    }
#endif

    // Zero-overhead read-only raw pointer view (valid while this Packet is alive)
    template <typename T>
    const T* view() const noexcept {
        return static_cast<const T*>(_data.get());
    }

 private:
    struct MetaEntry {
        std::string           key;
        std::shared_ptr<void> value;
        std::type_index       type{typeid(void)};
    };

    std::shared_ptr<void>  _data;
    TypeDescriptor         _type;
    uint64_t               _timestamp_ns{0};
    size_t                 _size_bytes{0};
    mutable std::mutex     _meta_mutex;
    std::vector<MetaEntry> _meta_chain;

    std::vector<BufferSlice> _slices;
};

using PacketPtr = std::shared_ptr<Packet>;

}  // namespace solis

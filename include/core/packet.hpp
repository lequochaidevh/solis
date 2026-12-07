#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <chrono>
#include <vector>
#include <unordered_map>

namespace solis {

constexpr uint64_t hash_type(const char* str, uint64_t hash = 14695981039346656037ULL) {
    return (*str == 0) ? hash : hash_type(str + 1, (hash ^ static_cast<uint64_t>(*str)) * 1099511628211ULL);
}

struct TypeDescriptor {
    std::string name;
    uint64_t    id;

    TypeDescriptor(std::string type_name = "any") : name(std::move(type_name)), id(hash_type(this->name.c_str())) {}

    bool is_compatible_with(const TypeDescriptor& other) const {
        return name == "any" || other.name == "any" || id == other.id;
    }
};

// A single immutable memory slice (Zero-Copy)
struct BufferSlice {
    std::shared_ptr<void> owner;  // Keeps memory alive via ref-counting
    const uint8_t*        ptr{nullptr};
    size_t                size{0};
};

struct Packet {
    std::shared_ptr<void> data;
    TypeDescriptor        type;
    uint64_t              timestamp_ns{0};
    size_t                size_bytes{0};

    // Zero-copy scatter-gather slices (used when appending/prepending data)
    std::vector<BufferSlice> slices;

    // Extensible type-erased metadata tags (e.g., headers, AI detections, CRC)
    std::unordered_map<std::string, std::shared_ptr<void>> meta;

    // Helper C++17 (Zero-copy ownership)
    template <typename T>
    static std::shared_ptr<Packet> make(std::shared_ptr<T> payload, const std::string& type_name) {
        auto pkt        = std::make_shared<Packet>();
        pkt->type       = TypeDescriptor(type_name);
        pkt->size_bytes = sizeof(T);
        pkt->timestamp_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();

        // Register primary payload as the first zero-copy slice
        const auto* raw_ptr = reinterpret_cast<const uint8_t*>(payload.get());
        pkt->data           = std::static_pointer_cast<void>(std::move(payload));
        pkt->slices.push_back(BufferSlice{pkt->data, raw_ptr, pkt->size_bytes});
        return pkt;
    }

    // Specialized factory for std::string so slice points to string characters (not std::string object)
    static std::shared_ptr<Packet> make(std::shared_ptr<std::string> payload, const std::string& type_name) {
        auto pkt        = std::make_shared<Packet>();
        pkt->type       = TypeDescriptor(type_name);
        pkt->size_bytes = payload->size();
        pkt->timestamp_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();

        const auto* raw_ptr = reinterpret_cast<const uint8_t*>(payload->data());
        pkt->data           = std::static_pointer_cast<void>(std::move(payload));
        pkt->slices.push_back(BufferSlice{pkt->data, raw_ptr, pkt->size_bytes});
        return pkt;
    }

    template <typename T>
    std::shared_ptr<T> get() const {
        return std::static_pointer_cast<T>(data);
    }

    // Create a shallow zero-copy clone of this Packet
    std::shared_ptr<Packet> shallow_clone() const { return std::make_shared<Packet>(*this); }

    // Zero-copy append: attaches a new memory block at the end
    template <typename T>
    void append_slice(std::shared_ptr<T> extra_owner, const uint8_t* ptr, size_t len) {
        slices.push_back(BufferSlice{std::static_pointer_cast<void>(std::move(extra_owner)), ptr, len});
        size_bytes += len;
    }

    // Zero-copy prepend: attaches a header slice at the front
    template <typename T>
    void prepend_slice(std::shared_ptr<T> header_owner, const uint8_t* ptr, size_t len) {
        slices.insert(slices.begin(), BufferSlice{std::static_pointer_cast<void>(std::move(header_owner)), ptr, len});
        size_bytes += len;
    }

    template <typename T>
    void set_meta(const std::string& key, std::shared_ptr<T> value) {
        meta[key] = std::static_pointer_cast<void>(std::move(value));
    }

    template <typename T>
    std::shared_ptr<T> get_meta(const std::string& key) const {
        auto it = meta.find(key);
        return (it != meta.end()) ? std::static_pointer_cast<T>(it->second) : nullptr;
    }
};

using PacketPtr = std::shared_ptr<Packet>;

}  // namespace solis

#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <chrono>
#include <vector>
#include <unordered_map>
#include <typeindex>

namespace solis {

constexpr uint64_t hash_type(const char* str, uint64_t hash = 14695981039346656037ULL) {
    return (*str == 0) ? hash : hash_type(str + 1, (hash ^ static_cast<uint64_t>(*str)) * 1099511628211ULL);
}

struct TypeDescriptor {
    std::string name;
    uint64_t    id;
    TypeDescriptor(std::string type_name = "any") : name(std::move(type_name)), id(hash_type(this->name.c_str())) {}
    bool is_compatible_with(const TypeDescriptor& other) const;
};

// A single immutable memory slice (Zero-Copy)
struct BufferSlice {
    std::shared_ptr<void> owner;  // Keeps memory alive via ref-counting
    const uint8_t*        ptr{nullptr};
    size_t                size{0};
};

struct MetaEntry {
    std::shared_ptr<void> value;
    std::type_index       type{typeid(void)};
};

struct Packet {
    std::shared_ptr<void> data;
    TypeDescriptor        type;
    uint64_t              timestamp_ns{0};
    size_t                size_bytes{0};
    // Zero-copy scatter-gather slices (used when appending/prepending data)
    std::vector<BufferSlice> slices;
    // Extensible type-erased metadata
    std::unordered_map<std::string, MetaEntry> meta;

    // Helper C++17 (Zero-copy ownership)
    template <typename T>
    static std::shared_ptr<Packet> make(std::shared_ptr<T> payload, const std::string& type_name) {
        auto pkt  = std::make_shared<Packet>();
        pkt->type = TypeDescriptor(type_name);
        pkt->timestamp_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();

        const uint8_t* raw_ptr = nullptr;
        if constexpr (std::is_same_v<T, std::string>) {
            pkt->size_bytes = payload ? payload->size() : 0;
            raw_ptr         = payload ? reinterpret_cast<const uint8_t*>(payload->data()) : nullptr;
        } else {
            pkt->size_bytes = sizeof(T);
            raw_ptr         = reinterpret_cast<const uint8_t*>(payload.get());
        }

        pkt->data = std::static_pointer_cast<void>(std::move(payload));
        pkt->slices.push_back(BufferSlice{pkt->data, raw_ptr, pkt->size_bytes});
        return pkt;
    }

    template <typename T>
    std::shared_ptr<T> get() const {
        return std::static_pointer_cast<T>(data);
    }

    // Create a shallow zero-copy clone of this Packet
    std::shared_ptr<Packet> shallow_clone() const { return std::make_shared<Packet>(*this); }

    static std::shared_ptr<Packet> make_writable(std::shared_ptr<Packet>& pkt) {
        if (pkt && pkt.use_count() > 1) {
            pkt = pkt->shallow_clone();
        }
        return pkt;
    }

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
        meta[key] = MetaEntry{std::move(value), std::type_index(typeid(T))};
    }

    template <typename T>
    std::shared_ptr<T> get_meta(const std::string& key) const {
        auto it = meta.find(key);
        if (it == meta.end() || it->second.type != std::type_index(typeid(T))) {
            return nullptr;
        }
        return std::static_pointer_cast<T>(it->second.value);
    }

    template <typename T>
    bool has_meta(const std::string& key) const {
        auto it = meta.find(key);
        return it != meta.end() && it->second.type == std::type_index(typeid(T));
    }
};

using PacketPtr = std::shared_ptr<Packet>;

}  // namespace solis

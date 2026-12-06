#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <chrono>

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

struct Packet {
    std::shared_ptr<void> data;
    TypeDescriptor        type;
    uint64_t              timestamp_ns{0};
    size_t                size_bytes{0};

    // Helper C++17 (Zero-copy ownership)
    template <typename T>
    static std::shared_ptr<Packet> make(std::shared_ptr<T> payload, const std::string& type_name) {
        auto pkt        = std::make_shared<Packet>();
        pkt->data       = std::static_pointer_cast<void>(std::move(payload));
        pkt->type       = TypeDescriptor(type_name);
        pkt->size_bytes = sizeof(T);
        pkt->timestamp_ns =
            std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
                .count();
        return pkt;
    }

    template <typename T>
    std::shared_ptr<T> get() const {
        return std::static_pointer_cast<T>(data);
    }
};

using PacketPtr = std::shared_ptr<Packet>;

}  // namespace solis

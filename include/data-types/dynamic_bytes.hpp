#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace solis {

struct DynamicBytes {
    std::vector<uint8_t> data;
    uint64_t             origin_timestamp_ns{0};

    DynamicBytes() = default;

    explicit DynamicBytes(std::vector<uint8_t> bytes, uint64_t ts_ns = 0)
        : data(std::move(bytes)), origin_timestamp_ns(ts_ns) {}

    DynamicBytes(const uint8_t* ptr, size_t size, uint64_t ts_ns = 0)
        : data(ptr, ptr + size), origin_timestamp_ns(ts_ns) {}

    size_t         size() const noexcept { return data.size(); }
    bool           empty() const noexcept { return data.empty(); }
    const uint8_t* bytes() const noexcept { return data.data(); }
    uint8_t*       bytes() noexcept { return data.data(); }

    // Safe zero-copy view as POD struct T (returns nullptr if size mismatch)
    template <typename T>
    const T* as() const noexcept {
        static_assert(std::is_trivially_copyable_v<T>, "T must be trivially copyable");
        if (data.size() != sizeof(T)) {
            return nullptr;
        }
        return reinterpret_cast<const T*>(data.data());
    }
};

}  // namespace solis

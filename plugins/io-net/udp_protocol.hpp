#pragma once

#include <cstdint>
#include <cstring>

namespace solis::net {

constexpr uint32_t kSolisUdpMagic      = 0x534F4C53;  // "SOLS"
constexpr uint8_t  kSolisUdpVersion    = 1;
constexpr size_t   kMaxUdpDatagramSize = 65507;  // Max IPv4 UDP payload

#pragma pack(push, 1)
struct SolisUdpHeader {
    uint32_t magic;
    uint8_t  version;
    uint8_t  flags;
    uint16_t type_name_len;
    uint64_t type_id;
    uint64_t timestamp_ns;
    uint32_t payload_size;
    uint32_t reserved;
};
#pragma pack(pop)

static_assert(sizeof(SolisUdpHeader) == 32, "SolisUdpHeader must be 32 bytes");

inline uint64_t host_to_be64(uint64_t val) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap64(val);
#else
    return val;
#endif
}

inline uint64_t be64_to_host(uint64_t val) { return host_to_be64(val); }

inline uint32_t host_to_be32(uint32_t val) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(val);
#else
    return val;
#endif
}

inline uint32_t be32_to_host(uint32_t val) { return host_to_be32(val); }

inline uint16_t host_to_be16(uint16_t val) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap16(val);
#else
    return val;
#endif
}

inline uint16_t be16_to_host(uint16_t val) { return host_to_be16(val); }

}  // namespace solis::net
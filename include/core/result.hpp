#pragma once

#include <cstdint>
#include <string_view>
#include <type_traits>
#include <utility>

namespace solis {

enum class Result : int32_t {
    Ok = 0,

    // 1000 - 1999: Property & Configuration Results
    UnknownKey       = 1001,
    InvalidValue     = 1002,
    MissingRequired  = 1003,
    InvalidConfig    = 1004,
    PendingResult    = 1005,
    ReadOnlyProperty = 1006,

    // 2000 - 2999: Pipeline, Element & Pad Topology Results
    ElementNotFound      = 2001,
    DuplicateElement     = 2002,
    PadNotFound          = 2003,
    PadAlreadyLinked     = 2004,
    PadDirectionMismatch = 2005,
    PadTypeMismatch      = 2006,
    CycleDetected        = 2007,

    // 3000 - 3999: Lifecycle & State Machine Results
    InvalidStateTransition = 3001,
    StateChangeFailed      = 3002,
    NotReady               = 3003,

    // 4000 - 4999: Hardware, I/O & OS Resource Results
    DeviceNotFound    = 4001,
    DeviceOpenFailed  = 4002,
    PermissionDenied  = 4003,
    IoReadWriteFailed = 4004,
    Timeout           = 4005,
    BindFailed        = 4006,

    // 5000 - 5999: Plugin & ABI Results
    PluginLoadFailed   = 5001,
    SymbolNotFound     = 5002,
    AbiVersionMismatch = 5003,
    DataLoadFailed     = 5004,

    // 9000 - 9999: System & Internal Results
    OutOfMemory     = 9001,
    InvalidArgument = 9002,
    InternalError   = 9003,
    UserError       = 9004
};

constexpr bool is_ok(Result res) noexcept { return res == Result::Ok; }

constexpr bool is_err(Result res) noexcept { return res != Result::Ok; }

// Zero-allocation static string lookup for C++ core, Bus messages, and C ABI
constexpr std::string_view result_to_string(Result res) noexcept {
    switch (res) {
        case Result::Ok:
            return "OK";

        // 1xxx: Property & Config
        case Result::UnknownKey:
            return "Unknown property key";
        case Result::InvalidValue:
            return "Invalid property value";
        case Result::MissingRequired:
            return "Missing required property";
        case Result::InvalidConfig:
            return "Invalid element configuration";
        case Result::PendingResult:
            return "Unacknowledged property error blocks state transition";
        case Result::ReadOnlyProperty:
            return "Property cannot be modified in current state";

        // 2xxx: Topology
        case Result::ElementNotFound:
            return "Element not found";
        case Result::DuplicateElement:
            return "Duplicate element name";
        case Result::PadNotFound:
            return "Pad not found";
        case Result::PadAlreadyLinked:
            return "Pad is already linked";
        case Result::PadDirectionMismatch:
            return "Incompatible pad directions";
        case Result::CycleDetected:
            return "Cycle detected in pipeline topology";

        // 3xxx: Lifecycle
        case Result::InvalidStateTransition:
            return "Invalid state transition";
        case Result::StateChangeFailed:
            return "Element state transition failed";
        case Result::NotReady:
            return "Element has not reached READY state";

        // 4xxx: Hardware / IO
        case Result::DeviceNotFound:
            return "Device or file path not found";
        case Result::DeviceOpenFailed:
            return "Failed to open device or resource";
        case Result::PermissionDenied:
            return "Permission denied";
        case Result::IoReadWriteFailed:
            return "Hardware or stream I/O operation failed";
        case Result::Timeout:
            return "Operation timed out";
        case Result::BindFailed:
            return "Failed to bind socket or endpoint";

        // 5xxx: Plugin
        case Result::PluginLoadFailed:
            return "Failed to load shared plugin library";
        case Result::SymbolNotFound:
            return "Required plugin entry symbol not found";
        case Result::AbiVersionMismatch:
            return "Plugin ABI version mismatch";

        // 9xxx: System
        case Result::OutOfMemory:
            return "Memory allocation failed";
        case Result::InvalidArgument:
            return "Invalid argument";
        case Result::InternalError:
            return "Internal framework error";

        default:
            return "Unknown result code";
    }
}

// Pure C++17 monadic sequence runner: executes steps in order and short-circuits on the first error
template <typename... Steps>
[[nodiscard]] constexpr Result chain(Steps&&... steps) {
    Result res = Result::Ok;
    // Fold expression over comma operator: stops evaluating remaining steps as soon as is_err(res) is true
    ((is_ok(res) && is_err(res = std::forward<Steps>(steps)())), ...);
    return res;
}

// Returns true if res is Result::Ok; otherwise logs the error to stderr and returns false
inline bool report(Result res, std::string_view context = "") noexcept {
    if (is_ok(res)) {
        return true;
    }

    const auto msg = result_to_string(res);
    if (context.empty()) {
        std::fprintf(stderr, "[SOLIS] (%d) %.*s\n", static_cast<int>(res), static_cast<int>(msg.size()), msg.data());
    } else {
        std::fprintf(stderr, "[SOLIS] %.*s: (%d) %.*s\n", static_cast<int>(context.size()), context.data(),
                     static_cast<int>(res), static_cast<int>(msg.size()), msg.data());
    }
    return false;
}

}  // namespace solis

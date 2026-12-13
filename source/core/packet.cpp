#include "packet.hpp"

namespace solis {

bool TypeDescriptor::is_compatible_with(const TypeDescriptor& other) const {
    if (name == "any" || other.name == "any") {
        return true;
    }
    if (id == other.id && name == other.name) {
        return true;
    }

    auto match_prefix = [](std::string_view pattern, std::string_view target) noexcept {
        if (pattern.size() > 2 && pattern.substr(pattern.size() - 2) == ".*") {
            std::string_view prefix = pattern.substr(0, pattern.size() - 1);
            return target.size() >= prefix.size() && target.substr(0, prefix.size()) == prefix;
        }
        return false;
    };

    return match_prefix(name, other.name) || match_prefix(other.name, name);
}

}  // namespace solis
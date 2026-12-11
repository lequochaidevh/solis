#include "core/packet.hpp"

namespace solis {

bool TypeDescriptor::is_compatible_with(const TypeDescriptor& other) const {
    if (name == "any" || other.name == "any") {
        return true;
    }
    if (id == other.id && name == other.name) {
        return true;
    }

    auto match_prefix = [](const std::string& pattern, const std::string& target) {
        if (pattern.size() > 2 && pattern.compare(pattern.size() - 2, 2, ".*") == 0) {
            std::string_view prefix(pattern.data(), pattern.size() - 1);
            return target.compare(0, prefix.size(), prefix) == 0;
        }
        return false;
    };

    return match_prefix(name, other.name) || match_prefix(other.name, name);
}

}  // namespace solis
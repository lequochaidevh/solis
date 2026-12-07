#include "core/packet.hpp"

namespace solis {

bool TypeDescriptor::is_compatible_with(const TypeDescriptor& other) const {
    return name == "any" || other.name == "any" || id == other.id;
}

}  // namespace solis
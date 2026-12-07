#include "core/pad.hpp"

namespace solis {

const std::string& Pad::name() const { return _name; }

const TypeDescriptor& Pad::caps() const { return _caps; }

Element* Pad::parent() const { return _parent; }

void SinkPad::receive(const PacketPtr& packet) {
    if (_chain_cb) {
        _chain_cb(packet);
    }
}

bool SrcPad::link(const std::shared_ptr<SinkPad>& sink) {
    if (!sink || !_caps.is_compatible_with(sink->caps())) {
        return false;  // Type mismatch!
    }
    _peer = sink;
    return true;
}

void SrcPad::push(const PacketPtr& packet) {
    if (auto peer = _peer.lock()) {
        peer->receive(packet);
    }
}

}  // namespace solis
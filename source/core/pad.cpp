#include "core/pad.hpp"

namespace solis {

const std::string& Pad::name() const { return _name; }

const TypeDescriptor& Pad::caps() const { return _caps; }

Element* Pad::parent() const { return _parent; }

uint64_t Pad::add_probe(ProbeCallback cb) {
    if (!cb) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(_probe_mutex);
    uint64_t                    id = _next_probe_id++;
    _probes.push_back(ProbeEntry{id, std::move(cb)});
    return id;
}

void Pad::remove_probe(uint64_t probe_id) {
    std::lock_guard<std::mutex> lock(_probe_mutex);
    _probes.erase(std::remove_if(_probes.begin(), _probes.end(),
                                 [probe_id](const ProbeEntry& entry) { return entry.id == probe_id; }),
                  _probes.end());
}

bool Pad::run_probes(PacketPtr& packet) {
    std::vector<ProbeEntry> snapshot;
    {
        std::lock_guard<std::mutex> lock(_probe_mutex);
        if (_probes.empty()) {
            return true;
        }
        snapshot = _probes;
    }

    for (const auto& entry : snapshot) {
        if (!entry.cb(packet) || !packet) {
            return false;
        }
    }
    return true;
}

void SinkPad::receive(const PacketPtr& packet) {
    PacketPtr current = packet;
    if (!packet) {
        return;
    }
    if (!run_probes(current)) {
        return;
    }
    if (_chain_cb) {
        _chain_cb(current);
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
    if (!packet) {
        return;
    }
    PacketPtr current = packet;
    if (!run_probes(current)) {
        return;
    }
    if (auto peer = _peer.lock()) {
        peer->receive(current);
    }
}

bool SrcPad::is_linked() const { return !_peer.expired(); }

}  // namespace solis
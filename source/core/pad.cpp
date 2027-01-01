#include "pad.hpp"

#include "element.hpp"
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

Pad::CallbackReturnState Pad::run_probes(const PacketPtr& packet) {
    std::vector<ProbeEntry> snapshot;
    {
        std::lock_guard<std::mutex> lock(_probe_mutex);
        if (_probes.empty()) return CallbackReturnState::Continue;
        snapshot = _probes;
    }

    for (const auto& entry : snapshot) {
        CallbackReturnState result = entry.cb(packet);
        if (result != CallbackReturnState::Continue) return result;
    }
    return CallbackReturnState::Continue;
}

void SinkPad::receive(const PacketPtr& packet) {
    if (!packet || (run_probes(packet) == CallbackReturnState::DropData)) return;

    if (_parent) {
        SOLIS_CORE_LOG_DEBUG(_parent->name(), "SinkPad '" + _name + "' received packet (type='" + packet->type().name +
                                                  "')" + " use_count=" + std::to_string(packet.use_count()));
    }

    if (_chain_cb) {
        _chain_cb(packet);
    }
    SOLIS_CORE_LOG_SCOPE();
}

Result SrcPad::link(const std::shared_ptr<SinkPad>& sink) {
    if (!sink || !_caps.is_compatible_with(sink->caps())) {
        return Result::PadTypeMismatch;
    }
    _peer = sink;
    return Result::Ok;
}

void SrcPad::push(const PacketPtr& packet) {
    if (!packet || (run_probes(packet) == CallbackReturnState::DropData)) return;
    if (auto peer = _peer.lock()) {
        peer->receive(packet);
    }
}

bool SrcPad::is_linked() const { return !_peer.expired(); }

std::shared_ptr<SinkPad> SrcPad::peer() const { return _peer.lock(); }

}  // namespace solis